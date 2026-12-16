#ifndef OPENFGBL_OTA_H
#define OPENFGBL_OTA_H

#include <stdbool.h>
#include <fgbl/commands.h>

typedef enum {
    OPENFGBL_OTA_APPLIED,
    OPENFGBL_OTA_REJECTED,
    OPENFGBL_OTA_BAD_REGION_SIGNATURE,
    OPENFGBL_OTA_UNAVAILABLE,
    OPENFGBL_OTA_FAILED,
    OPENFGBL_OTA_VERIFY_FAILED,
} OpenFgblOtaResult;

/* Start after the first payload block and hold the indicator for the final check. */
typedef void (*OpenFgblOtaActivity)(bool active);
/* The first erase is the boundary after which low supply must not cause reset. */
typedef void (*OpenFgblOtaCheckSupply)(bool writing);
typedef bool (*OpenFgblOtaVerify)(const uint8_t digest[32], const uint8_t signature[512]);

/* Inspect the staged container in file order. Start with an empty scan
 * report. False means only payload verification remains. Keep the report
 * and FGBL_SERVICE_BLOCK_MAX bytes of scratch intact across calls. */
bool openfgbl_ota_inspect(const FgblStorage *store, uint8_t *scratch, FgblDiagnostics *report, bool start);

/* Called once at boot with a sector of scratch RAM and a pending request. */
OpenFgblOtaResult openfgbl_apply_update(FgblStorage *store, uint8_t sector[FGBL_FLASH_SECTOR_SIZE],
                                        OpenFgblOtaActivity activity, OpenFgblOtaCheckSupply check_supply,
                                        OpenFgblOtaVerify verify_0006, FgblDiagnostics *report);

#endif
