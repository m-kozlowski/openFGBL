#include "openfgbl/diagnostics.h"
#include "openfgbl/nor_stm32h753.h"
#include "openfgbl/ota.h"
#include "openfgbl/public_keys.h"
#include "openfgbl/platform_stm32h753.h"
#include "openfgbl/service_commands.h"
#include "openfgbl/service_fdcan.h"
#include "openfgbl/storage_stm32h753.h"
#include "signature.h"
#include "service_flash.h"
#include "service_ble.h"
#include "stm32h753xx.h"

extern volatile uint32_t openfgbl_itcm_manifest[];
volatile uint32_t openfgbl_recovery_action;
static FgblService service;

static uint8_t check_enable_security(void)
{
    if (!openfgbl_writes_ready()) return FGBL_SERVICE_WRITE_FAILURE;
    if (openfgbl_security_state() == OPENFGBL_SECURITY_CONFLICT) return OPENFGBL_SERVICE_SECURITY_CONFLICT;
    /* A CAN session can outlive a sector-zero erase. Never reset into that gap. */
    if (openfgbl_storage.failed_sectors) return FGBL_SERVICE_VERIFY_FAILURE;
    FgblStorageResult status = openfgbl_check_fgbl(&openfgbl_storage);
    if (status != STORAGE_OK) return status;
    OpenFgblImageStatus image = openfgbl_check_apcx(&openfgbl_storage);
    if (image.read_error_address) return FGBL_SERVICE_READ_FAILURE;
    return openfgbl_image_valid(image) ? FGBL_SERVICE_OK : FGBL_SERVICE_VERIFY_FAILURE;
}

static uint8_t disable_security(void)
{
    if (!openfgbl_writes_ready()) return FGBL_SERVICE_WRITE_FAILURE;
    if (!openfgbl_can_disable_security()) return OPENFGBL_SERVICE_SECURITY_CONFLICT;
    /* The client will reset on success. A damaged APCX can be repaired in CAN recovery. */
    FgblStorageResult status = openfgbl_check_boot_sector();
    if (status != STORAGE_OK) return status;

    /* Manual entry can interrupt a pending enable, even between its two resets. */
    uint32_t request = openfgbl_backup_read(3);
    if (request == OPENFGBL_BKP3_ENABLE_SECURITY || request == OPENFGBL_BKP3_INIT_SECURITY ||
        request == OPENFGBL_BKP3_VERIFY_SECURITY) {
        openfgbl_backup_write(3, OPENFGBL_BKP3_CONSUMED);
        if (openfgbl_backup_read(3) != OPENFGBL_BKP3_CONSUMED) return FGBL_SERVICE_WRITE_FAILURE;
    }
    return openfgbl_disable_security() ? FGBL_SERVICE_OK : FGBL_SERVICE_VERIFY_FAILURE;
}

static OpenFgblCommands commands = {
    .storage = &openfgbl_storage,
    .public_keys = &openfgbl_public_keys,
    .inspect = openfgbl_inspect,
    .security_info = openfgbl_security_info,
    .check_enable_security = check_enable_security,
    .disable_security = disable_security,
    .flash_readable = openfgbl_service_flash_readable,
};

static void service_after_send(void *context, uint8_t command)
{
    (void)context;
    /* Only arm the request once the final response frame has been sent. */
    if (command == OPENFGBL_SERVICE_ENABLE_SECURITY) {
        openfgbl_backup_write(3, OPENFGBL_BKP3_ENABLE_SECURITY);
    } else if (command == FGBL_SERVICE_RESET) {
        openfgbl_ble_stop();
        openfgbl_fdcan_stop();
        openfgbl_system_reset();
    }
}

static void rescue_if_protected(void)
{
    if (!openfgbl_has_secure_area()) return;
    openfgbl_itcm_manifest[0] = 0;
    openfgbl_fdcan_stop();
    if (!openfgbl_load_rescue_image()) openfgbl_system_reset();
    __DSB();
    __ISB();
    openfgbl_exit_secure_area(FGBL_SRAM_BASE);
}

static __attribute__((noreturn)) void service_loop(OpenFgblBootAction reason, bool ota_image_error)
{
    /* A replacement bootloader may leave ITCM intact across a service reset. */
    openfgbl_itcm_manifest[0] = 0;
    openfgbl_recovery_action = reason;
    commands.entry.reason = reason;
    commands.entry.reset_flags = RCC->RSR;
    openfgbl_watchdog_set_ota(false);
    openfgbl_supply_stop();
    if (!openfgbl_service_clocks() || !openfgbl_timer_start()) {
        rescue_if_protected();
        openfgbl_system_reset();
    }
    if (ota_image_error) openfgbl_ota_image_error();
    else openfgbl_service_led_start();
    FgblServiceIo io;
    unsigned failures = 0;
    for (;;) {
        if (openfgbl_fdcan_init(&io) == 0) {
            io.after_send = service_after_send;
            openfgbl_storage.housekeeping = io.housekeeping;
            openfgbl_storage.ready = openfgbl_service_supply_ready;
            failures = 0;
            commands.scan.remaining = FGBL_DIAG_COMPLETE;
            fgbl_service_init(&service, io, openfgbl_service_request, &commands);
            openfgbl_ble_start(&service);
            while (openfgbl_fdcan_clock_ready()) {
                if (openfgbl_ble_active()) {
                    /* Keep stale CAN fragments out of the next session. */
                    uint8_t frame[8], length;
                    io.housekeeping(io.context);
                    io.receive(io.context, frame, &length);
                } else {
                    fgbl_service_poll(&service);
                    if (service.receiving || service.pending) continue;
                }
                openfgbl_ble_poll();
            }
            openfgbl_ble_stop();
        } else if (++failures == 3) {
            rescue_if_protected();
            failures = 0;
        }
        openfgbl_watchdog_refresh();
        if (!openfgbl_fdcan_reclock_needed()) continue;

        /* Between requests, release both muxes before changing the common
         * PLL reference. Sector zero may be blank, so stay in RAM. */
        openfgbl_fdcan_stop();
        openfgbl_nor_stop();
        openfgbl_service_supply_stop();
        while (!openfgbl_service_clocks()) {
            rescue_if_protected();
            openfgbl_watchdog_refresh();
        }
    }
}

static __attribute__((noreturn)) void service_run(OpenFgblBootAction reason)
{
    service_loop(reason, false);
}

static __attribute__((noreturn)) void service_failure(OpenFgblBootAction reason, uint8_t operation, uint8_t error)
{
    commands.entry.failure = (FgblDiagnosticEvent){.operation = operation, .error = error};
    service_run(reason);
}

static bool supply_good(void)
{
    int sample = openfgbl_supply_read();
    if (sample < 0) service_failure(OPENFGBL_RECOVER_SUPPLY, OPENFGBL_DIAG_SUPPLY, OPENFGBL_DIAG_TIMEOUT);
    return sample >= OPENFGBL_SUPPLY_MIN;
}

static bool next_sample(uint32_t *tick)
{
    uint32_t now;
    do { now = openfgbl_millis(); } while (now == *tick);
    *tick = now;
    openfgbl_watchdog_refresh();
    return supply_good();
}

static void check_startup_supply(void)
{
    uint32_t tick = openfgbl_millis();
    if (!supply_good()) {
        while (!next_sample(&tick)) {}
        openfgbl_system_reset();
    }
    uint32_t start = tick;
    bool dip = false;
    do {
        if (!next_sample(&tick)) dip = true;
    } while (tick - start < OPENFGBL_SUPPLY_STABLE_MS);
    if (dip) openfgbl_system_reset();
}

static void ota_check_supply(bool writing)
{
    openfgbl_watchdog_refresh();
    if (supply_good()) return;
    if (!writing) openfgbl_system_reset();
    /* A reset could strand a partially replaced boot sector. Pause at
     * an idle flash boundary until the supply stays good for 100 ms. */
    uint32_t tick = openfgbl_millis();
    for (;;) {
        while (!next_sample(&tick)) {}
        uint32_t start = tick;
        while (next_sample(&tick)) {
            if (tick - start >= OPENFGBL_SUPPLY_STABLE_MS) return;
        }
    }
}

static OpenFgblImageStatus installed_image(bool pending_ota)
{
    OpenFgblImageStatus image = openfgbl_check_apcx(&openfgbl_storage);
    OpenFgblBootDecision decision = openfgbl_boot_decide(image);
    if (decision.write_bkp4) openfgbl_backup_write(4, decision.bkp4);
    if (decision.action != OPENFGBL_BOOT_APPL) {
        openfgbl_image_failure(&commands.entry.failure, image);
        service_loop(decision.action, pending_ota);
    }
    return image;
}

static bool verify_0006(const uint8_t digest[32], const uint8_t signature[512])
{
    openfgbl_backup_write(4, 0);
    if (openfgbl_verify_signature(digest, signature)) return true;
    openfgbl_backup_write(4, OPENFGBL_BKP4_BAD_SIGNATURE);
    return false;
}

static __attribute__((noreturn)) void pending_update(void)
{
    /* A replacement bootloader must not inherit our RPC identity. */
    openfgbl_itcm_manifest[0] = 0;
    openfgbl_watchdog_set_ota(true);
    uint8_t *sector = (uint8_t *)FGBL_SRAM_BASE;
    OpenFgblOtaVerify verify = (openfgbl_public_keys.policy & OPENFGBL_REQUIRE_OTA0006_SIGNATURE) ? verify_0006 : NULL;
    OpenFgblOtaResult result = openfgbl_apply_update(&openfgbl_storage, sector, openfgbl_ota_activity,
                                                     ota_check_supply, verify, &commands.entry);
    switch (result) {
    case OPENFGBL_OTA_UNAVAILABLE:
        /* Request one installed boot only if the existing image is usable. */
        installed_image(true);
        openfgbl_backup_write(3, OPENFGBL_BKP3_REQUEST);
        break;
    case OPENFGBL_OTA_BAD_REGION_SIGNATURE:
    case OPENFGBL_OTA_REJECTED:
        if (result == OPENFGBL_OTA_BAD_REGION_SIGNATURE)
            openfgbl_backup_write(4, OPENFGBL_BKP4_BAD_REGION_SIGNATURE);
        openfgbl_backup_write(5, OPENFGBL_BKP5_UPDATE_CLEARED);
        break;
    case OPENFGBL_OTA_APPLIED:
        openfgbl_backup_write(5, OPENFGBL_BKP5_UPDATE_CLEARED);
        openfgbl_backup_write(4, 0);
        openfgbl_backup_write(1, OPENFGBL_BKP1_UPDATE_APPLIED);
        openfgbl_backup_write(3, OPENFGBL_BKP3_REQUEST);
        break;
    case OPENFGBL_OTA_VERIFY_FAILED:
        service_loop(OPENFGBL_RECOVER_UPDATE, true);
    case OPENFGBL_OTA_FAILED:
        service_run(OPENFGBL_RECOVER_UPDATE);
    }
    openfgbl_system_reset();
}

void openfgbl_main(void)
{
    /* RSS can leave the pins disabled even with no secure area after an interrupted request. */
    if ((FLASH->OPTSR_CUR & FLASH_OPTSR_SECURITY) && !openfgbl_has_secure_area()) {
        openfgbl_restore_swd_pins();
    }
    if (!openfgbl_select_hsi()) {
        rescue_if_protected();
        openfgbl_system_reset();
    }
    bool hardware_watchdog = openfgbl_platform_init();
    /* The APPL driver refreshes IWDG1 only in hardware-start mode. */
    if (!hardware_watchdog && openfgbl_enable_hw_iwdg()) openfgbl_system_reset();
    openfgbl_backup_enable();
    if (!hardware_watchdog)
        service_failure(OPENFGBL_RECOVER_WATCHDOG_MODE, OPENFGBL_DIAG_WATCHDOG, OPENFGBL_DIAG_SETUP);
    if (openfgbl_service_entry_requested()) service_run(OPENFGBL_RECOVER_MANUAL);

    uint32_t attempts = openfgbl_backup_read(0);
    if (attempts >= 11u) {
        commands.entry.boot_count = attempts;
        openfgbl_backup_write(0, 0);
        service_run(OPENFGBL_RECOVER_BOOT_LIMIT);
    }
    if (!openfgbl_clocks_start())
        service_failure(OPENFGBL_RECOVER_CLOCK, OPENFGBL_DIAG_CLOCK_START, OPENFGBL_DIAG_SETUP);
    openfgbl_backup_write(0, attempts + 1u);
    uint32_t request = openfgbl_backup_read(3);
    openfgbl_backup_write(3, OPENFGBL_BKP3_CONSUMED);
    bool enable = request == OPENFGBL_BKP3_ENABLE_SECURITY || request == OPENFGBL_BKP3_INIT_SECURITY;
    if (request != OPENFGBL_BKP3_REQUEST) {
        FgblStorageResult status = openfgbl_check_boot_sector();
        if (status != STORAGE_OK) {
            commands.entry.failure.region = FGBL_DIAG_FGBL;
            commands.entry.failure.operation = OPENFGBL_DIAG_CHECK;
            bool read_error = status == STORAGE_READ_FAILURE;
            commands.entry.failure.error = read_error ? OPENFGBL_DIAG_READ : OPENFGBL_DIAG_CRC;
            service_run(read_error ? OPENFGBL_RECOVER_READ_ERROR : OPENFGBL_RECOVER_INVALID_IMAGE);
        }
        if (request == OPENFGBL_BKP3_VERIFY_SECURITY && openfgbl_security_state() != OPENFGBL_SECURITY_ACTIVE) {
            service_failure(OPENFGBL_RECOVER_SECURITY, OPENFGBL_DIAG_PROTECTION, OPENFGBL_DIAG_MISMATCH);
        }
        if (!enable) {
            if (!openfgbl_supply_start())
                service_failure(OPENFGBL_RECOVER_SUPPLY, OPENFGBL_DIAG_SUPPLY, OPENFGBL_DIAG_SETUP);
            check_startup_supply();
            if (openfgbl_backup_read(5) == OPENFGBL_BKP5_UPDATE_PENDING) pending_update();
            openfgbl_supply_stop();
        }
    }

    OpenFgblImageStatus image = installed_image(false);
    if (enable && (openfgbl_backup_read(3) != OPENFGBL_BKP3_CONSUMED ||
                   !openfgbl_enable_security(request == OPENFGBL_BKP3_INIT_SECURITY))) {
        service_failure(OPENFGBL_RECOVER_SECURITY, OPENFGBL_DIAG_PROTECTION, OPENFGBL_DIAG_SETUP);
    }
    if (!openfgbl_clocks_handoff())
        service_failure(OPENFGBL_RECOVER_CLOCK, OPENFGBL_DIAG_HANDOFF, OPENFGBL_DIAG_SETUP);
    openfgbl_watchdog_refresh();
    openfgbl_publish_boot_info(openfgbl_boot_sector_secure());
    openfgbl_backup_write(0, 0);
    if (openfgbl_has_secure_area()) {
        /* Request debug access after RSS exit as in FGBL 2.1. */
        openfgbl_restore_swd_pins();
        openfgbl_exit_secure_area(OPENFGBL_APPL_BASE);
    }
    SCB->VTOR = OPENFGBL_APPL_BASE;
    __DSB();
    __ISB();
    openfgbl_jump_to_appl(image.msp, image.reset);
}
