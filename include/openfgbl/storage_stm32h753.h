#ifndef OPENFGBL_STORAGE_STM32H753_H
#define OPENFGBL_STORAGE_STM32H753_H

#include <stdbool.h>
#include <fgbl/storage.h>

bool openfgbl_enable_hw_iwdg(void);
bool openfgbl_load_rescue_image(void);

extern FgblStorage openfgbl_storage;
FgblStorageResult openfgbl_check_boot_sector(void);
bool openfgbl_boot_sector_secure(void);
bool openfgbl_has_secure_area(void);
bool openfgbl_service_flash_readable(uint32_t address, uint16_t length);

typedef enum {
    OPENFGBL_SECURITY_CONFLICT,
    OPENFGBL_SECURITY_OFF,
    OPENFGBL_SECURITY_UNCONFIGURED,
    OPENFGBL_SECURITY_ACTIVE,
} OpenFgblSecurityState;

OpenFgblSecurityState openfgbl_security_state(void);
bool openfgbl_enable_security(bool initialize_only);
bool openfgbl_can_disable_security(void);
bool openfgbl_disable_security(void);
void openfgbl_security_info(uint8_t flags[2]);

#endif
