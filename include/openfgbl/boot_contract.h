#ifndef OPENFGBL_BOOT_CONTRACT_H
#define OPENFGBL_BOOT_CONTRACT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fgbl/storage.h>

#define OPENFGBL_FGBL_BASE UINT32_C(0x08000000)
#define OPENFGBL_CONF_BASE UINT32_C(0x08020000)
#define OPENFGBL_APPL_BASE UINT32_C(0x08040000)
#define OPENFGBL_FGBL_SIZE 0x020000u
#define OPENFGBL_CONF_SIZE 0x020000u
#define OPENFGBL_APPL_SIZE 0x1c0000u
#define OPENFGBL_APCX_SIZE (OPENFGBL_CONF_SIZE + OPENFGBL_APPL_SIZE)
#define OPENFGBL_FGCB_SIZE (OPENFGBL_FGBL_SIZE + OPENFGBL_APCX_SIZE)

#define OPENFGBL_BKP1_UPDATE_APPLIED UINT32_C(0x7231)
#define OPENFGBL_BKP3_REQUEST UINT32_C(0x1b183ca7)
#define OPENFGBL_BKP3_ENABLE_SECURITY UINT32_C(0xa1c01075)
#define OPENFGBL_BKP3_INIT_SECURITY UINT32_C(0x4f465349)
#define OPENFGBL_BKP3_VERIFY_SECURITY UINT32_C(0x4f465356)
#define OPENFGBL_BKP3_CONSUMED UINT32_C(0x91c1d9aa)
#define OPENFGBL_BKP5_UPDATE_PENDING UINT32_C(0x78043955)
#define OPENFGBL_BKP5_UPDATE_CLEARED UINT32_C(0x78041234)
#define OPENFGBL_BKP4_BAD_IMAGE UINT32_C(0x7016)
#define OPENFGBL_BKP4_BAD_SIGNATURE UINT32_C(0x7101)
#define OPENFGBL_BKP4_BAD_REGION_SIGNATURE UINT32_C(0x7102)

typedef struct {
    bool conf_crc_ok;
    bool appl_crc_ok;
    uint8_t bad_signature_region;
    uint32_t read_error_address;
    uint32_t msp;
    uint32_t reset;
} OpenFgblImageStatus;

static inline bool openfgbl_image_valid(OpenFgblImageStatus image)
{
    return image.conf_crc_ok && image.appl_crc_ok && !image.bad_signature_region && !image.read_error_address;
}

typedef enum {
    OPENFGBL_BOOT_APPL = 0,
    OPENFGBL_RECOVER_INVALID_IMAGE = 3,
    OPENFGBL_RECOVER_MANUAL = 5,
    OPENFGBL_RECOVER_READ_ERROR = 7,
    OPENFGBL_RECOVER_WATCHDOG_MODE = 8,
    OPENFGBL_RECOVER_UPDATE = 9,
    OPENFGBL_RECOVER_SECURITY = 10,
    OPENFGBL_RECOVER_BOOT_LIMIT = 11,
    OPENFGBL_RECOVER_SUPPLY = 12,
    OPENFGBL_RECOVER_CLOCK = 13,
} OpenFgblBootAction;

typedef struct {
    OpenFgblBootAction action;
    bool write_bkp4;
    uint32_t bkp4;
} OpenFgblBootDecision;

FgblStorageResult openfgbl_check_fgbl(const FgblStorage *store);
OpenFgblImageStatus openfgbl_check_apcx(const FgblStorage *store);
OpenFgblBootDecision openfgbl_boot_decide(OpenFgblImageStatus image);
void openfgbl_publish_boot_info(bool secure);

#endif
