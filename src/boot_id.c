#include "openfgbl/boot_contract.h"
#include "openfgbl/public_keys.h"
#include "stm32h753xx.h"

typedef struct {
    char version[24];
    uint32_t product;
    uint32_t major;
    uint32_t minor;
} OpenFgblBootId;

_Static_assert(sizeof(OpenFgblBootId) == 36, "legacy boot ID layout");

__attribute__((section(".boot_id"), used))
const OpenFgblBootId openfgbl_legacy_boot_id = {
    "1.1.0.736edbdfd", 46, 1, 0
};

typedef struct {
    uint32_t magic;
    uint32_t format;
    uint8_t secure;
    uint8_t padding[3];
    OpenFgblBootId id;
    uint8_t public_key_sha256[32];
    uint8_t reserved[176];
} OpenFgblBootInfo;

_Static_assert(offsetof(OpenFgblBootInfo, secure) == 8, "security status offset");
_Static_assert(offsetof(OpenFgblBootInfo, id) == 0x0c, "boot ID offset");
_Static_assert(offsetof(OpenFgblBootInfo, public_key_sha256) == 0x30, "key digest offset");
_Static_assert(sizeof(OpenFgblBootInfo) == 256, "boot-info size");

extern volatile OpenFgblBootInfo openfgbl_itcm_boot_info;

void openfgbl_publish_boot_info(bool secure)
{
    static const OpenFgblBootId id = {"2.1.0.8046cc2bd", 46, 1, 0};
    volatile OpenFgblBootInfo *info = &openfgbl_itcm_boot_info;
    volatile uint8_t *bytes = (volatile uint8_t *)info;
    for (unsigned i = sizeof(info->magic); i < sizeof(*info); i++) bytes[i] = 0;
    info->format = 1;
    info->secure = secure;
    info->id = id;
    if (openfgbl_public_keys.count) {
        for (unsigned i = 0; i < sizeof(info->public_key_sha256); i++)
            info->public_key_sha256[i] = openfgbl_public_keys.keys[0].sha256[i];
    }
    /* Reset invalidates the record. Publish only after every field is ready. */
    __DMB();
    info->magic = UINT32_C(0xcafebead);
}
