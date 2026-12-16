#ifndef OPENFGBL_UPGRADE_FILE_H
#define OPENFGBL_UPGRADE_FILE_H

#include <stdbool.h>
#include <fgbl/storage.h>

/* A single read-only view of the used part of Upgrade.abc, after its length. */
typedef struct {
    const FgblStorage *store;
    uint32_t size;
    uint16_t *retries, *recovered;
    bool read_error, missing;
} UpgradeFile;

/* The counters belong to the caller, which can retain them on early exit. */
bool upgrade_mount(UpgradeFile *file, const FgblStorage *store, uint16_t *retries, uint16_t *recovered);
bool upgrade_open(UpgradeFile *file);
bool upgrade_read(UpgradeFile *file, uint32_t offset, uint8_t *out, uint32_t size);

#endif
