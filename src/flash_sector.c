#include "flash_sector.h"

enum { SECTOR = FGBL_FLASH_SECTOR_SIZE };

FgblStorageResult openfgbl_program_sector(FgblStorage *store, uint32_t address, const uint8_t *sector,
                                          void (*check_supply)(bool writing), uint32_t *failed)
{
    /* Leave whole erased flash words untouched, including their ECC. */
    unsigned start = 0;
    for (unsigned i = 0; i < SECTOR; i += FGBL_FLASH_WORD_SIZE) {
        unsigned next = i + FGBL_FLASH_WORD_SIZE;
        bool erased = openfgbl_erased_word(sector + i);
        if (!erased && next - start < 4096 && next != SECTOR) continue;
        unsigned length = (erased ? i : next) - start;
        if (length) {
            if (check_supply) check_supply(true);
            FgblStorageResult result = fgbl_write(store, FGBL_TARGET_FGCB, address + start, sector + start, length);
            if (result != STORAGE_OK) {
                if (failed) *failed = address + start;
                return result;
            }
        }
        start = next;
    }
    return STORAGE_OK;
}
