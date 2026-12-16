#include "openfgbl/storage_stm32h753.h"
#include <fgbl/memory.h>
#include "flash_sector.h"
#include "supply_stm32h753.h"
#include "timer_stm32h753.h"

#include <stdint.h>

#include "openfgbl/platform_stm32h753.h"
#include "openfgbl/nor_stm32h753.h"

#include "openfgbl/boot_contract.h"
#include "stm32h753xx.h"

#define FLASH_ERROR_BITS (FLASH_SR_WRPERR | FLASH_SR_PGSERR | FLASH_SR_STRBERR | FLASH_SR_INCERR | \
                          FLASH_SR_OPERR | FLASH_SR_RDPERR | FLASH_SR_RDSERR | FLASH_SR_SNECCERR | \
                          FLASH_SR_DBECCERR | FLASH_SR_CRCRDERR)

extern int openfgbl_flash_copy(uint32_t address, uint8_t *destination, uint16_t length);
extern int openfgbl_secure_copy(uint32_t address, uint8_t *destination, uint16_t length);
extern const uint8_t openfgbl_secure_load[], openfgbl_flash_load[], openfgbl_flash_byte[], openfgbl_flash_failed[];

/* Only a precise flash ECC fault at the guarded load can resume. */
void openfgbl_flash_fault(uint32_t *frame)
{
    uint32_t address = frame[0];
    /* ES0392 2.2.6-7: the guarded loads use stacked R0 as their address. */
    uint32_t faults = SCB->CFSR;
    if ((frame[6] != (uintptr_t)openfgbl_flash_load && frame[6] != (uintptr_t)openfgbl_flash_byte &&
         frame[6] != (uintptr_t)openfgbl_secure_load) ||
        (faults & ~SCB_CFSR_BFARVALID_Msk) != SCB_CFSR_PRECISERR_Msk ||
        address < OPENFGBL_FGBL_BASE || address >= OPENFGBL_APPL_BASE + OPENFGBL_APPL_SIZE) goto fatal;
    if (address < OPENFGBL_FGBL_BASE + FGBL_FLASH_BANK_SIZE) {
        if (!(FLASH->SR1 & FLASH_SR_DBECCERR)) goto fatal;
        FLASH->CCR1 = FLASH_CCR_CLR_DBECCERR;
    } else {
        if (!(FLASH->SR2 & FLASH_SR_DBECCERR)) goto fatal;
        FLASH->CCR2 = FLASH_CCR_CLR_DBECCERR;
    }
    SCB->CFSR = faults;
    SCB->HFSR = SCB_HFSR_FORCED_Msk;
    frame[6] = (uintptr_t)openfgbl_flash_failed;
    __DSB();
    return;
fatal:
    openfgbl_system_reset();
}

static int read_storage(void *context, uint8_t target, uint32_t offset,
                        uint8_t *destination, uint16_t length)
{
    (void)context;
    openfgbl_watchdog_refresh();
    if (target == FGBL_TARGET_FGCB) return openfgbl_flash_copy(offset, destination, length);
    if (target == FGBL_TARGET_SPIN) return openfgbl_nor_read(offset, destination, length, true);
    return fgbl_memory_read(target, offset, destination, length);
}

static int read_secure_boot(void *context, uint8_t target, uint32_t offset,
                            uint8_t *destination, uint16_t length)
{
    (void)context;
    if (target != FGBL_TARGET_FGCB || offset < OPENFGBL_FGBL_BASE ||
        offset > OPENFGBL_CONF_BASE - length || !length ||
        ((offset | (uintptr_t)destination | length) & 3u)) return 0;
    openfgbl_watchdog_refresh();
    return openfgbl_secure_copy(offset, destination, length);
}

bool openfgbl_load_rescue_image(void)
{
    extern uint8_t __rescue_start[], __rescue_end[];
    extern const uint8_t __rescue_load[];
    /* Replace any earlier OTA or service data at the destination. */
    uint16_t size = (uint16_t)((uintptr_t)__rescue_end - (uintptr_t)__rescue_start);
    return read_secure_boot(0, FGBL_TARGET_FGCB, (uintptr_t)__rescue_load, __rescue_start, size);
}

FgblStorageResult openfgbl_check_boot_sector(void)
{
    static const FgblStorage protected_boot = {.read = read_secure_boot};
    return openfgbl_check_fgbl(openfgbl_boot_sector_secure() ? &protected_boot : &openfgbl_storage);
}

static inline __attribute__((always_inline)) bool boot_sector_writable(void)
{
    uint32_t options = FLASH->OPTSR_CUR;
    uint32_t forbidden = FLASH_OPTSR_OPT_BUSY | FLASH_OPTSR_SWAP_BANK_OPT | FLASH_OPTSR_SECURITY;
    return !(options & forbidden) && (options & FLASH_OPTSR_RDP) == 0xaa00u &&
           (FLASH->WPSN_CUR1 & 1u) && !(FLASH->SR1 & (FLASH_SR_QW | FLASH_SR_BSY | FLASH_SR_WBNE));
}

static int can_erase_flash(void *context, uint32_t address, uint32_t length)
{
    (void)context;
    uint32_t start = address - OPENFGBL_FGBL_BASE;
    if (start >= OPENFGBL_FGCB_SIZE || !length || length > OPENFGBL_FGCB_SIZE - start ||
        (start | length) % FGBL_FLASH_SECTOR_SIZE) return 0;
    if (!start && !boot_sector_writable()) return 0;

    /* Avoid erasing a bootable first sector before discovering a protected
     * sector later in the same target. */
    uint32_t writable = (FLASH->WPSN_CUR1 & FLASH_WPSN_WRPSN) |
                        ((FLASH->WPSN_CUR2 & FLASH_WPSN_WRPSN) << 8);
    uint32_t mask = ((1u << (length / FGBL_FLASH_SECTOR_SIZE)) - 1u)
                    << (start / FGBL_FLASH_SECTOR_SIZE);
    uint32_t busy = FLASH_SR_QW | FLASH_SR_BSY | FLASH_SR_WBNE | FLASH_SR_CRC_BUSY;
    if ((mask & 0x00ffu) && (FLASH->SR1 & busy)) return 0;
    if ((mask & 0xff00u) && (FLASH->SR2 & busy)) return 0;
    return (writable & mask) == mask;
}

/* Stay in DTCM until bank access is safe. A stuck controller or timer
 * must eventually let the watchdog reset the device. */
static inline __attribute__((always_inline)) int flash_ready(volatile uint32_t *status, uint32_t timeout_ms)
{
    uint32_t start = TIM2->CNT, last = start, sampled = start;
    while (*status & (FLASH_SR_QW | FLASH_SR_BSY)) {
        uint32_t now = TIM2->CNT;
        if (now - start >= timeout_ms * TIMER_TICKS_PER_MS) {
            while (*status & (FLASH_SR_QW | FLASH_SR_BSY)) {}
            return 0;
        }
        if (now - sampled >= TIMER_TICKS_PER_MS) {
            supply_sample();
            sampled = now;
        }
        /* A sector erase can take the entire nominal OTA watchdog period. */
        if (now - last >= 250u * TIMER_TICKS_PER_MS) {
            IWDG1->KR = 0xaaaau;
            last = now;
        }
    }
    /* QW may clear while the last ADC conversion crosses the deadline. */
    if (sampled != start && TIM2->CNT - start >= timeout_ms * TIMER_TICKS_PER_MS) return 0;
    return (*status & FLASH_ERROR_BITS) == 0;
}

__attribute__((section(".ramfunc"), noinline))
static int flash_operation(uint32_t address, const uint8_t *source,
                           uint32_t length, int erase)
{
    if (address < OPENFGBL_CONF_BASE && !boot_sector_writable()) return 0;
    int bank2 = address >= OPENFGBL_FGBL_BASE + FGBL_FLASH_BANK_SIZE;
    volatile uint32_t *control = bank2 ? &FLASH->CR2 : &FLASH->CR1;
    volatile uint32_t *status = bank2 ? &FLASH->SR2 : &FLASH->SR1;
    volatile uint32_t *ccr = bank2 ? &FLASH->CCR2 : &FLASH->CCR1;
    volatile uint32_t *keyr = bank2 ? &FLASH->KEYR2 : &FLASH->KEYR1;
    if ((*control & FLASH_CR_LOCK) != 0) {
        *keyr = 0x45670123u;
        *keyr = 0xcdef89abu;
    }
    if ((*control & FLASH_CR_LOCK) != 0) {
        return 0;
    }
    *ccr = FLASH_ERROR_BITS | FLASH_SR_EOP;
    IWDG1->KR = 0xaaaau;
    int ok = 1;
    if (erase) {
        uint32_t sector = (address - OPENFGBL_FGBL_BASE) % FGBL_FLASH_BANK_SIZE / FGBL_FLASH_SECTOR_SIZE;
        *control = FLASH_CR_PSIZE | (sector << FLASH_CR_SNB_Pos) | FLASH_CR_SER;
        *control |= FLASH_CR_START;
        ok = flash_ready(status, 5000u);
    } else {
        for (uint32_t pos = 0; pos < length && ok; pos += FGBL_FLASH_WORD_SIZE) {
            *control = FLASH_CR_PSIZE | FLASH_CR_PG;
            volatile uint32_t *destination =
                (volatile uint32_t *)(uintptr_t)(address + pos);
            for (unsigned word = 0; word < 8; word++) {
                uint32_t value = 0;
                for (unsigned byte = 0; byte < 4; byte++) {
                    value |= (uint32_t)source[pos + word * 4u + byte] << (8u * byte);
                }
                destination[word] = value;
            }
            __asm__ volatile("dsb" ::: "memory");
            ok = flash_ready(status, 100u);
            if (ok) IWDG1->KR = 0xaaaau;
        }
    }
    *control = FLASH_CR_LOCK;
    return ok;
}

/* OPTSTART commits the entire option set. Refuse any unrelated staged change. */
static inline __attribute__((always_inline)) bool option_mirrors_match(uint32_t scar1)
{
    return FLASH->PRAR_CUR1 == FLASH->PRAR_PRG1 && FLASH->PRAR_CUR2 == FLASH->PRAR_PRG2 &&
           scar1 == FLASH->SCAR_PRG1 && FLASH->SCAR_CUR2 == FLASH->SCAR_PRG2 &&
           FLASH->WPSN_CUR1 == FLASH->WPSN_PRG1 && FLASH->WPSN_CUR2 == FLASH->WPSN_PRG2 &&
           FLASH->BOOT_CUR == FLASH->BOOT_PRG;
}

static bool options_ready(uint32_t current)
{
    uint32_t forbidden = FLASH_OPTSR_OPT_BUSY | FLASH_OPTSR_OPTCHANGEERR | FLASH_OPTSR_SWAP_BANK_OPT;
    uint32_t busy = FLASH_SR_QW | FLASH_SR_BSY | FLASH_SR_WBNE | FLASH_SR_CRC_BUSY;
    return !(current & forbidden) && (current & FLASH_OPTSR_RDP) == 0xaa00u &&
           FLASH->OPTCR == FLASH_OPTCR_OPTLOCK && !((FLASH->SR1 | FLASH->SR2) & busy) &&
           FLASH->OPTSR_PRG == current && option_mirrors_match(FLASH->SCAR_CUR1);
}

/* RM0433 4.4.3: only the secure application may resize its own area
 * without erasing. Keep DMES1, return to DTCM for reload and readback. */
#define EMPTY_FGBL_AREA (FLASH_SCAR_DMES | FLASH_SCAR_SEC_AREA_START)

__attribute__((section(".text.secure_options"), noinline))
static bool release_fgbl_area(void)
{
    FLASH->SCAR_PRG1 = EMPTY_FGBL_AREA;
    if (FLASH->OPTSR_PRG != FLASH->OPTSR_CUR || !option_mirrors_match(EMPTY_FGBL_AREA)) return false;
    FLASH->OPTCR = FLASH_OPTCR_OPTSTART;
    return true;
}

__attribute__((section(".ramfunc"), noinline))
static bool program_options(uint32_t desired, bool release_area)
{
    if (!openfgbl_writes_ready()) return false;
    uint32_t scar1 = release_area ? EMPTY_FGBL_AREA : FLASH->SCAR_CUR1;
    /* ES0392 2.2.5: option reload can use the application's flash latency. */
    uint32_t acr = FLASH->ACR;
    FLASH->ACR = (acr & ~FLASH_ACR_LATENCY) | FLASH_ACR_LATENCY_7WS;
    __DSB();
    bool ok = false;
    if ((FLASH->ACR & FLASH_ACR_LATENCY) != FLASH_ACR_LATENCY_7WS) goto restore;

    IWDG1->KR = 0xaaaau;
    FLASH->OPTKEYR = 0x08192a3bu;
    FLASH->OPTKEYR = 0x4c5d6e7fu;
    if (FLASH->OPTCR & FLASH_OPTCR_OPTLOCK) goto restore;
    bool started;
    if (release_area) {
        started = release_fgbl_area();
    } else {
        FLASH->OPTSR_PRG = desired;
        started = FLASH->OPTSR_PRG == desired && option_mirrors_match(scar1);
        if (started) FLASH->OPTCR = FLASH_OPTCR_OPTSTART;
    }
    if (started) {
        __DSB();
        /* Wait in DTCM for acknowledgement and reload. IWDG1 bounds each
         * wait if the controller stalls. TIM2 starts after this check. */
        while (FLASH->OPTCR & FLASH_OPTCR_OPTSTART) {}
        openfgbl_watchdog_refresh();
        while (FLASH->OPTSR_CUR & FLASH_OPTSR_OPT_BUSY) {}
        ok = FLASH->OPTSR_CUR == desired && FLASH->OPTSR_PRG == desired &&
             FLASH->SCAR_CUR1 == scar1 && option_mirrors_match(scar1);
    }
    FLASH->OPTCR = FLASH_OPTCR_OPTLOCK;
    ok = ok && (FLASH->OPTCR & FLASH_OPTCR_OPTLOCK);
restore:
    FLASH->ACR = acr;
    __DSB();
    __ISB();
    return ok;
}

bool openfgbl_enable_hw_iwdg(void)
{
    uint32_t current = FLASH->OPTSR_CUR;
    return (current & FLASH_OPTSR_IWDG1_SW) && !(current & FLASH_OPTSR_SECURITY) &&
           options_ready(current) && program_options(current & ~FLASH_OPTSR_IWDG1_SW, false);
}

static int erase_storage(void *context, uint8_t target, uint32_t offset,
                         uint32_t length)
{
    (void)context;
    if (!openfgbl_writes_ready()) return 0;
    if (target == FGBL_TARGET_SPIN) {
        return openfgbl_nor_erase(offset, length);
    }
    return target == FGBL_TARGET_FGCB && flash_operation(offset, 0, 0, 1);
}

static int write_storage(void *context, uint8_t target, uint32_t offset,
                         const uint8_t *source, uint16_t length)
{
    if (!openfgbl_writes_ready()) return 0;
    if (target == FGBL_TARGET_SPIN) return openfgbl_nor_write(offset, source, length);
    if (target != FGBL_TARGET_FGCB) return fgbl_memory_write(target, offset, source, length);

    /* OTA has its own checkpoints. In service, qualify the next flash
     * word with the bank idle. A partial write requires a fresh erase. */
    uint32_t chunk = openfgbl_storage.ready ? FGBL_FLASH_WORD_SIZE : length;
    for (uint32_t pos = 0; pos < length; pos += chunk) {
        /* Leave erased words and their ECC untouched. The core verifies
         * every byte of the request, including the skipped words. */
        if (openfgbl_storage.ready && openfgbl_erased_word(source + pos)) continue;
        if (pos && !openfgbl_storage.ready(context)) return 0;
        if (!flash_operation(offset + pos, source + pos, chunk, 0)) return 0;
    }
    __DSB();
    return 1;
}

FgblStorage openfgbl_storage = {
    .read = read_storage,
    .erase = erase_storage,
    .write = write_storage,
    .can_erase_flash = can_erase_flash,
};

static uint32_t first_page(uint32_t scar)
{
    return (scar & FLASH_SCAR_SEC_AREA_START) >> FLASH_SCAR_SEC_AREA_START_Pos;
}

static uint32_t last_page(uint32_t scar)
{
    return (scar & FLASH_SCAR_SEC_AREA_END) >> FLASH_SCAR_SEC_AREA_END_Pos;
}

static bool area_present(uint32_t scar)
{
    /* Equal bounds denote the entire bank (RM0433 5.5.2). */
    return first_page(scar) <= last_page(scar);
}

bool openfgbl_has_secure_area(void)
{
    return (FLASH->OPTSR_CUR & FLASH_OPTSR_SECURITY) &&
           (area_present(FLASH->SCAR_CUR1) || area_present(FLASH->SCAR_CUR2));
}

static bool overlaps(uint32_t address, uint32_t length, uint32_t base, uint32_t scar)
{
    uint32_t first = first_page(scar), last = last_page(scar);
    if (first > last) return false;
    uint32_t start = base + (first == last ? 0 : first * 256u);
    uint32_t end = base + (first == last ? FGBL_FLASH_BANK_SIZE : (last + 1u) * 256u);
    return address < end && (address >= start || start - address < length);
}

/* Service runs before RSS exit. Only internal validation may read secure flash. */
bool openfgbl_service_flash_readable(uint32_t address, uint16_t length)
{
    uint32_t options = FLASH->OPTSR_CUR;
    if (!(options & FLASH_OPTSR_SECURITY)) return true;
    if (options & (FLASH_OPTSR_OPT_BUSY | FLASH_OPTSR_SWAP_BANK_OPT)) return false;
    return !overlaps(address, length, OPENFGBL_FGBL_BASE, FLASH->SCAR_CUR1) &&
           !overlaps(address, length, OPENFGBL_FGBL_BASE + FGBL_FLASH_BANK_SIZE, FLASH->SCAR_CUR2);
}

bool openfgbl_boot_sector_secure(void)
{
    /* The 2.1 handoff requires an exact bank-one match in 256-byte pages. */
    uint32_t options = FLASH->OPTSR_CUR, scar = FLASH->SCAR_CUR1;
    return (options & (FLASH_OPTSR_SECURITY | FLASH_OPTSR_SWAP_BANK_OPT)) == FLASH_OPTSR_SECURITY &&
           first_page(scar) == 0 && last_page(scar) == OPENFGBL_FGBL_SIZE / 256u - 1u;
}

OpenFgblSecurityState openfgbl_security_state(void)
{
    uint32_t current = FLASH->OPTSR_CUR;
    if (!options_ready(current) || (current & FLASH_OPTSR_IWDG1_SW) ||
        area_present(FLASH->SCAR_CUR2)) return OPENFGBL_SECURITY_CONFLICT;
    /* Provisioning must also verify the requested erase policy. _SBE only checks bounds. */
    if (openfgbl_boot_sector_secure() && (FLASH->SCAR_CUR1 & FLASH_SCAR_DMES)) {
        return OPENFGBL_SECURITY_ACTIVE;
    }
    if (area_present(FLASH->SCAR_CUR1) ||
        (FLASH->BOOT_CUR & FLASH_BOOT_ADD0) != (OPENFGBL_FGBL_BASE >> 16)) {
        return OPENFGBL_SECURITY_CONFLICT;
    }
    return current & FLASH_OPTSR_SECURITY ? OPENFGBL_SECURITY_UNCONFIGURED : OPENFGBL_SECURITY_OFF;
}

typedef struct {
    uint32_t size;
    uint32_t address;
    uint32_t remove_during_bank_erase;
} SecureArea;

bool openfgbl_enable_security(bool initialize_only)
{
    OpenFgblSecurityState state = openfgbl_security_state();
    if (state == OPENFGBL_SECURITY_CONFLICT) return false;
    if (state == OPENFGBL_SECURITY_ACTIVE) return true;
    if (state == OPENFGBL_SECURITY_OFF) {
        /* Secure access, including the RSS table, starts after reset (RM0433 5.3.3). */
        if (initialize_only || !program_options(FLASH->OPTSR_CUR | FLASH_OPTSR_SECURITY, false)) return false;
        openfgbl_backup_write(3, OPENFGBL_BKP3_INIT_SECURITY);
        if (openfgbl_backup_read(3) != OPENFGBL_BKP3_INIT_SECURITY) return false;
        openfgbl_system_reset();
    }

    /* H753 RSS table, RM0433 5.4.1. The ROM owns SCAR programming and reset. */
    typedef void (*InitAreas)(uint32_t count, const SecureArea *areas);
    InitAreas initialize = *(InitAreas const volatile *)0x1ff09518u;
    /* Check both Thumb entries before committing to a protected boot. */
    uint32_t exit_entry = *(volatile const uint32_t *)0x1ff09514u;
    if (!(exit_entry & 1u) || exit_entry == UINT32_MAX ||
        !((uintptr_t)initialize & 1u) || (uintptr_t)initialize == UINT32_MAX) return false;
    SecureArea fgbl = {OPENFGBL_FGBL_SIZE, OPENFGBL_FGBL_BASE, 1};
    openfgbl_backup_write(3, OPENFGBL_BKP3_VERIFY_SECURITY);
    if (openfgbl_backup_read(3) != OPENFGBL_BKP3_VERIFY_SECURITY) return false;
    openfgbl_watchdog_refresh();
    initialize(1, &fgbl);
    openfgbl_backup_write(3, OPENFGBL_BKP3_CONSUMED);
    return false;
}

static bool pcrop_empty(uint32_t prar)
{
    return ((prar & FLASH_PRAR_PROT_AREA_START) >> FLASH_PRAR_PROT_AREA_START_Pos) >
           ((prar & FLASH_PRAR_PROT_AREA_END) >> FLASH_PRAR_PROT_AREA_END_Pos);
}

bool openfgbl_can_disable_security(void)
{
    /* Once the area is gone, RSS uses the regular BOOT0 address again. */
    return openfgbl_security_state() != OPENFGBL_SECURITY_CONFLICT &&
           (FLASH->BOOT_CUR & FLASH_BOOT_ADD0) == (OPENFGBL_FGBL_BASE >> 16) &&
           pcrop_empty(FLASH->PRAR_CUR1) && pcrop_empty(FLASH->PRAR_CUR2);
}

bool openfgbl_disable_security(void)
{
    if (!openfgbl_can_disable_security()) return false;
    OpenFgblSecurityState state = openfgbl_security_state();
    if (state == OPENFGBL_SECURITY_OFF) return true;
    if (state == OPENFGBL_SECURITY_ACTIVE) {
        if (!program_options(FLASH->OPTSR_CUR, true)) return false;
    }
    /* A second commit is legal only after both current areas are empty.
     * A new request can resume here after an interrupted second step. */
    if (!openfgbl_can_disable_security() ||
        openfgbl_security_state() != OPENFGBL_SECURITY_UNCONFIGURED) return false;
    if (!program_options(FLASH->OPTSR_CUR & ~FLASH_OPTSR_SECURITY, false)) return false;
    return openfgbl_security_state() == OPENFGBL_SECURITY_OFF;
}

void openfgbl_security_info(uint8_t flags[2])
{
    uint32_t options = FLASH->OPTSR_CUR;
    if (options & FLASH_OPTSR_OPT_BUSY) {
        flags[0] = 0xff;
        flags[1] = 0xff;
    } else {
        flags[0] = (uint8_t)((options & FLASH_OPTSR_SECURITY) != 0);
        flags[1] = (uint8_t)(flags[0] && area_present(FLASH->SCAR_CUR1));
    }
}
