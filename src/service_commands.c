#include "openfgbl/service_commands.h"
#include "openfgbl/version.h"
#include "lz4.h"
#include <fgbl/commands.h>

static const uint8_t build_id[16] = OPENFGBL_BUILD_ID;
static uint8_t raw_block[FGBL_SERVICE_BLOCK_MAX];
static LZ4_stream_t compression_state;

static void security_info(void *context, FgblSecurityInfo *info)
{
    OpenFgblCommands *commands = context;
    uint8_t flags[2] = {FGBL_SECURITY_UNKNOWN, FGBL_SECURITY_UNKNOWN};
    if (commands->security_info) commands->security_info(flags);
    const OpenFgblPublicKeys *keys = commands->public_keys;
    *info = (FgblSecurityInfo){
        .security_enabled = flags[0],
        .fgbl_secure = flags[1],
        .fgbl_signature = false,
        .apcx_signature = (keys->policy & OPENFGBL_REQUIRE_APCX_SIGNATURES) != 0,
        .ota0006_signature = (keys->policy & OPENFGBL_REQUIRE_OTA0006_SIGNATURE) != 0,
        .allow_fgbl_0005 = !(keys->policy & OPENFGBL_DISALLOW_OTA0005_FGBL),
        .allow_fgbl_0006 = !(keys->policy & OPENFGBL_DISALLOW_OTA0006_FGBL),
        .key_count = keys->count,
        .legacy = FGBL_LEGACY_OPENFGBL,
        .policy = keys->policy,
    };
    /* Manual service can run before boot sector validation. */
    if (keys->count > sizeof(info->digests) / sizeof(info->digests[0])) return;
    for (unsigned i = 0; i < keys->count; i++) info->digests[i] = keys->keys[i].sha256;
}

static bool diagnostics(void *context, uint8_t mode, FgblDiagnostics *report)
{
    OpenFgblCommands *commands = context;
    if (mode == FGBL_DIAG_QUICK) {
        *report = commands->entry;
        return true;
    }
    FgblDiagnostics *scan = &commands->scan;
    bool start = mode == FGBL_DIAG_START;
    if (start) *scan = commands->entry;
    else if (scan->remaining == FGBL_DIAG_COMPLETE) return false;
    scan->remaining = commands->inspect(scan, raw_block, start);
    *report = *scan;
    return true;
}

static FgblServiceReply reply(uint8_t status, uint16_t length, bool deferred)
{
    FgblServiceReply result = {status, length, deferred};
    return result;
}

FgblServiceReply openfgbl_service_dispatch(
    void *context, uint8_t command, const uint8_t *request,
    uint16_t request_length, uint8_t *response)
{
    OpenFgblCommands *commands = context;
    /* A scan borrows raw_block between requests. Never resume after a
     * command which could change storage or reuse the codec workspace. */
    if (command != FGBL_SERVICE_DIAGNOSTICS || request_length != 1 || request[0] != FGBL_DIAG_CONTINUE)
        commands->scan.remaining = FGBL_DIAG_COMPLETE;
    uint8_t status;
    if (command == OPENFGBL_SERVICE_ENABLE_SECURITY) {
        if (request_length) return reply(FGBL_SERVICE_BAD_LENGTH, 0, false);
        if (!commands->check_enable_security) return reply(FGBL_SERVICE_BAD_COMMAND, 0, false);
        status = commands->check_enable_security();
        return reply(status, 0, status == FGBL_SERVICE_OK);
    }
    if (command == OPENFGBL_SERVICE_DISABLE_SECURITY) {
        if (request_length) return reply(FGBL_SERVICE_BAD_LENGTH, 0, false);
        if (!commands->disable_security) return reply(FGBL_SERVICE_BAD_COMMAND, 0, false);
        return reply(commands->disable_security(), 0, false);
    }
    FgblServiceCommands common = {
        .storage = commands->storage,
        .build_id = build_id,
        .raw_block = raw_block,
        .compression_state = &compression_state,
        .security_info = security_info,
        .diagnostics = commands->inspect ? diagnostics : NULL,
        .context = commands,
        .flash_readable = commands->flash_readable,
    };
    return fgbl_service_dispatch(&common, command, request, request_length, response);
}
