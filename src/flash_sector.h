#ifndef OPENFGBL_FLASH_SECTOR_H
#define OPENFGBL_FLASH_SECTOR_H

#include <fgbl/storage.h>

static inline bool openfgbl_erased_word(const uint8_t *data)
{
    for (unsigned i = 0; i < FGBL_FLASH_WORD_SIZE; i++) {
        if (data[i] != 0xff) return false;
    }
    return true;
}

/* Program a freshly erased sector. OTA supplies an extra voltage checkpoint
 * and requests the failing address. CAN checks supply in the driver. */
FgblStorageResult openfgbl_program_sector(FgblStorage *store, uint32_t address, const uint8_t *sector,
                                          void (*check_supply)(bool writing), uint32_t *failed);

#endif
