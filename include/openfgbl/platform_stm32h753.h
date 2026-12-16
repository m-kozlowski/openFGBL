#ifndef OPENFGBL_PLATFORM_STM32H753_H
#define OPENFGBL_PLATFORM_STM32H753_H

#include <stdbool.h>
#include <stdint.h>

bool openfgbl_platform_init(void);
bool openfgbl_select_hsi(void);
bool openfgbl_clocks_start(void);
bool openfgbl_clocks_handoff(void);
bool openfgbl_service_clocks(void);
bool openfgbl_writes_ready(void);
bool openfgbl_d2_ready(void);
bool openfgbl_adc_clock_start(void);
void openfgbl_adc_clock_stop(void);
bool openfgbl_spi_clock_start(void);
bool openfgbl_fdcan_clock_select(void);
bool openfgbl_fdcan_clock_ready(void);
bool openfgbl_fdcan_reclock_needed(void);
bool openfgbl_wait_flag(volatile uint32_t *reg, uint32_t mask);
void openfgbl_watchdog_refresh(void);
void openfgbl_watchdog_set_ota(bool ota);
/* The stock 22 V threshold lies between ADC codes 2198 and 2199. */
#define OPENFGBL_SUPPLY_MIN 2199
#define OPENFGBL_SUPPLY_STABLE_MS 100u
bool openfgbl_supply_start(void);
void openfgbl_supply_stop(void);
int openfgbl_supply_read(void);
void openfgbl_service_supply_poll(void);
void openfgbl_service_supply_stop(void);
bool openfgbl_service_supply_ready(void *context);
int openfgbl_timer_start(void);
void openfgbl_service_led_start(void);
void openfgbl_ota_activity(bool active);
void openfgbl_ota_image_error(void);
uint32_t openfgbl_millis(void);
void openfgbl_backup_enable(void);
void openfgbl_restore_swd_pins(void);
uint32_t openfgbl_backup_read(unsigned slot);
void openfgbl_backup_write(unsigned slot, uint32_t value);
__attribute__((noreturn)) void openfgbl_system_reset(void);
__attribute__((noreturn)) void openfgbl_exit_secure_area(uint32_t vectors);
__attribute__((noreturn)) void openfgbl_jump_to_appl(uint32_t msp, uint32_t reset);

#endif
