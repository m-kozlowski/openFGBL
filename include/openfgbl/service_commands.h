#ifndef OPENFGBL_SERVICE_COMMANDS_H
#define OPENFGBL_SERVICE_COMMANDS_H

#include "openfgbl/public_keys.h"
#include <fgbl/commands.h>

enum {
    OPENFGBL_SERVICE_ENABLE_SECURITY = 0x0d,
    OPENFGBL_SERVICE_DISABLE_SECURITY = 0x0e,
    OPENFGBL_SERVICE_SECURITY_CONFLICT = 0x0e,
};

typedef struct {
    FgblStorage *storage;
    const OpenFgblPublicKeys *public_keys;
    FgblDiagnostics entry;
    FgblDiagnostics scan;
    uint8_t (*inspect)(FgblDiagnostics *report, uint8_t *scratch, bool start);
    void (*security_info)(uint8_t flags[2]);
    uint8_t (*check_enable_security)(void);
    uint8_t (*disable_security)(void);
    bool (*flash_readable)(uint32_t address, uint16_t length);
} OpenFgblCommands;

FgblServiceReply openfgbl_service_dispatch(
    void *context, uint8_t command, const uint8_t *request,
    uint16_t request_length, uint8_t *response);

#endif
