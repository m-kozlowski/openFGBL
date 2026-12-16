#include "service_flash.h"
#include "flash_sector.h"
#include "openfgbl/service_commands.h"
#include "openfgbl/storage_stm32h753.h"
#include "stm32h753xx.h"

#include <string.h>

enum { SECTOR = FGBL_FLASH_SECTOR_SIZE };

/* The service has one active request. Only the sector image and its address
 * live across requests. The host can access AXI SRAM but not D2 SRAM1. */
static union {
    uint8_t bytes[SECTOR];
    uint32_t words[SECTOR / sizeof(uint32_t)];
} sector_copy __attribute__((section(".sector_copy"), aligned(32)));
static uint32_t cached;

typedef struct {
    uint32_t sector;
    uint32_t resume;
    bool refused;
} FlashAttempt;

static FlashAttempt attempt;

static bool select_sector(uint32_t base)
{
    if (cached == base) return true;
    cached = 0;
    for (unsigned pos = 0; pos < SECTOR; pos += 4096) {
        if (!openfgbl_service_flash_readable(base + pos, 4096) ||
            fgbl_read(&openfgbl_storage, FGBL_TARGET_FGCB, base + pos, sector_copy.bytes + pos, 4096) != STORAGE_OK)
            return false;
    }
    cached = base;
    return true;
}

static int track_write(void *context, uint8_t target, uint32_t address, const uint8_t *data, uint16_t length)
{
    /* A request can straddle two sectors. On retry the core still verifies
     * the first fragment, but only the failed sector needs programming. */
    if (address < attempt.resume) return 1;
    uint32_t base = address & ~(SECTOR - 1u);
    attempt.refused = true;
    if (!openfgbl_storage.can_erase_flash(context, base, SECTOR) || !select_sector(base)) return 0;
    uint8_t *destination = sector_copy.bytes + (address - base);
    for (unsigned i = 0; i < length; i++) {
        if (destination[i] != 0xff) return 0;
    }
    memcpy(destination, data, length);
    attempt.refused = false;
    attempt.sector = base;
    return openfgbl_storage.write(context, target, address, data, length);
}

static int track_erase(void *context, uint8_t target, uint32_t address, uint32_t length)
{
    cached = 0;
    attempt.sector = address;
    return openfgbl_storage.erase(context, target, address, length);
}

static FgblServiceReply dispatch(OpenFgblCommands *commands, uint8_t command, const uint8_t *request,
                                 uint16_t length, uint8_t *response)
{
    FgblStorage tracked = openfgbl_storage;
    tracked.erase = track_erase;
    tracked.write = track_write;
    commands->storage = &tracked;
    FgblServiceReply result = openfgbl_service_dispatch(commands, command, request, length, response);
    commands->storage = &openfgbl_storage;
    if (!attempt.refused) openfgbl_storage.failed_sectors = tracked.failed_sectors;
    return result;
}

FgblServiceReply openfgbl_service_request(void *context, uint8_t command, const uint8_t *request,
                                         uint16_t length, uint8_t *response)
{
    if (!length || request[0] != FGBL_TARGET_FGCB ||
        (command != FGBL_SERVICE_ERASE && command != FGBL_SERVICE_WRITE && command != FGBL_SERVICE_WRITE_LZ4))
        return openfgbl_service_dispatch(context, command, request, length, response);

    RCC->AHB2ENR |= RCC_AHB2ENR_SRAM1EN;
    (void)RCC->AHB2ENR;
    __DSB();
    attempt = (FlashAttempt){0};
    FgblServiceReply result = dispatch(context, command, request, length, response);
    if (attempt.refused || !attempt.sector) return result;
    uint32_t base = attempt.sector;
    FgblStorage *store = &openfgbl_storage;
    if (command == FGBL_SERVICE_ERASE) {
        if (result.status && store->can_erase_flash(store->context, base, SECTOR))
            result.status = fgbl_erase(store, FGBL_TARGET_FGCB, base, SECTOR);
        if (!result.status) {
            /* Initialize ECC with full SRAM words before any byte stores. */
            for (unsigned i = 0; i < SECTOR / sizeof(uint32_t); i++) sector_copy.words[i] = UINT32_MAX;
            cached = base;
        }
        return result;
    }

    /* A voltage refusal before the next fragment leaves the previous
     * fragment intact. Only a marked sector needs recovery. */
    if (!result.status || !store->failed_sectors) return result;
    uint16_t failed = store->failed_sectors;
    cached = 0;
    if (!store->can_erase_flash(store->context, base, SECTOR)) return result;

    /* The copy already includes the failed fragment. Restore it through
     * the original driver so a failed recovery cannot start another one. */
    if (fgbl_erase(store, FGBL_TARGET_FGCB, base, SECTOR) != STORAGE_OK ||
        openfgbl_program_sector(store, base, sector_copy.bytes, NULL, NULL) != STORAGE_OK) {
        /* A successful erase cleared the mark. Restore it even if a voltage
         * check refused the first write of the recovery. */
        store->failed_sectors |= failed;
        return result;
    }
    cached = base;
    /* Let the core verify the repaired range against the request and
     * finish any remaining fragment in the next sector. */
    attempt.resume = base + SECTOR;
    return dispatch(context, command, request, length, response);
}
