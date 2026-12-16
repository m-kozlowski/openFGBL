#include "openfgbl/diagnostics.h"
#include "openfgbl/nor_stm32h753.h"
#include "openfgbl/ota.h"
#include "openfgbl/platform_stm32h753.h"
#include "openfgbl/storage_stm32h753.h"
#include "region.h"

/* One sector per request. Keep the running hash in DTCM and reuse the
 * codec workspace so that inspecting firmware never changes AXI SRAM. */
static void inspect_sector(FgblDiagnostics *report, uint8_t *scratch, uint32_t *cursor)
{
    static OpenFgblRegionCheck check;
    uint32_t address = *cursor;
    unsigned index = address < OPENFGBL_CONF_BASE ? 0 : address < OPENFGBL_APPL_BASE ? 1 : 2;
    uint32_t end = index == 0 ? OPENFGBL_CONF_BASE : index == 1 ? OPENFGBL_APPL_BASE :
                   OPENFGBL_APPL_BASE + OPENFGBL_APPL_SIZE;
    if (address <= OPENFGBL_APPL_BASE) {
        openfgbl_region_begin(&check, address);
        if (!index) report->rsa[index] = FGBL_DIAG_NA;
        else if (!check.require_signature) report->rsa[index] = FGBL_DIAG_NOT_REQUIRED;
    }
    uint32_t limit = address + FGBL_FLASH_SECTOR_SIZE;
    while (address < limit) {
        /* Respect the same flash access limits as a service read, including
         * when the running bootloader's original sector has been replaced. */
        if (!openfgbl_service_flash_readable(address, 1024)) {
            *cursor = end;
            return;
        }
        if (fgbl_read(&openfgbl_storage, FGBL_TARGET_FGCB, address, scratch, 1024) != STORAGE_OK) {
            report->crc[index] = FGBL_DIAG_READ_ERROR;
            *cursor = end;
            return;
        }
        address += 1024;
        openfgbl_region_update(&check, scratch, 1024, address == end);
    }
    *cursor = address;
    if (address == end) {
        report->crc[index] = check.crc ? FGBL_DIAG_INVALID : FGBL_DIAG_OK;
        if (!check.crc && check.require_signature)
            report->rsa[index] = check.bad_signature ? FGBL_DIAG_INVALID : FGBL_DIAG_OK;
    }
}

/* A busy device is unavailable for inspection. Do not enter the normal
 * long wait for a pending storage operation to finish. */
static int inspect_nor(void *context, uint8_t target, uint32_t offset, uint8_t *out, uint16_t length)
{
    (void)context;
    openfgbl_watchdog_refresh();
    return target == FGBL_TARGET_SPIN && openfgbl_nor_read(offset, out, length, false);
}

uint8_t openfgbl_inspect(FgblDiagnostics *report, uint8_t *scratch, bool start)
{
    static const FgblStorage nor = {.read = inspect_nor};
    static uint32_t cursor;
    if (start) {
        cursor = OPENFGBL_FGBL_BASE;
        if (report->reason != OPENFGBL_RECOVER_BOOT_LIMIT) report->boot_count = openfgbl_backup_read(0);
        report->pending = openfgbl_backup_read(5) == OPENFGBL_BKP5_UPDATE_PENDING ?
                          FGBL_DIAG_PENDING_YES : FGBL_DIAG_PENDING_NO;
        openfgbl_clock_diagnostics(report);
        openfgbl_fdcan_diagnostics(report);
        openfgbl_supply_diagnostics(report);
        return FGBL_DIAG_CHECKS;
    }
    if (cursor < OPENFGBL_FGBL_BASE + OPENFGBL_FGCB_SIZE) {
        inspect_sector(report, scratch, &cursor);
        return FGBL_DIAG_CHECKS;
    }

    bool mount = report->remaining != FGBL_DIAG_CONTAINER;
    if (mount && !openfgbl_nor_identify(report->jedec)) {
        report->volume = FGBL_DIAG_READ_ERROR;
        return FGBL_DIAG_COMPLETE;
    }
    if (openfgbl_ota_inspect(&nor, scratch, report, mount)) return FGBL_DIAG_COMPLETE;
    return FGBL_DIAG_CONTAINER;
}
