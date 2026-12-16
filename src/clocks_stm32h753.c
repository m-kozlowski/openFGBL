#include "openfgbl/platform_stm32h753.h"
#include "stm32h753xx.h"
#include "openfgbl/diagnostics.h"
#include "ble_uart.h"

bool openfgbl_wait_flag(volatile uint32_t *reg, uint32_t mask)
{
    uint32_t start = openfgbl_millis(), last = start;
    while ((*reg & mask) == 0) {
        uint32_t now = openfgbl_millis();
        if (now - start >= 1000u) return false;
        if (now != last) openfgbl_watchdog_refresh();
        last = now;
    }
    return true;
}

static uint32_t pll_dividers(uint32_t n, uint32_t p, uint32_t q)
{
    /* The three DIVR registers have the same layout. R is unused. */
    return ((n - 1u) << RCC_PLL1DIVR_N1_Pos) | ((p - 1u) << RCC_PLL1DIVR_P1_Pos) |
           ((q - 1u) << RCC_PLL1DIVR_Q1_Pos) | (1u << RCC_PLL1DIVR_R1_Pos);
}

/* Before TIM2 is available, count core cycles without enabling an IRQ.
 * 100 ms at 64 MHz, 32 ms at 200 MHz. IWDG1 covers a stopped core. */
static bool clock_wait(volatile uint32_t *reg, uint32_t mask, uint32_t expected)
{
    if ((*reg & mask) == expected) return true;
    SysTick->LOAD = 6400000u - 1u;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    while ((*reg & mask) != expected && !(SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk)) {}
    SysTick->CTRL = 0;
    SysTick->LOAD = 0;
    SysTick->VAL = 0;
    return (*reg & mask) == expected;
}

bool openfgbl_d2_ready(void)
{
    return clock_wait(&RCC->CR, RCC_CR_D2CKRDY, RCC_CR_D2CKRDY);
}

bool openfgbl_select_hsi(void)
{
    RCC->CR |= RCC_CR_HSION;
    if (!clock_wait(&RCC->CR, RCC_CR_HSIRDY, RCC_CR_HSIRDY)) return false;
    RCC->CFGR &= ~RCC_CFGR_SW;
    return clock_wait(&RCC->CFGR, RCC_CFGR_SWS, RCC_CFGR_SWS_HSI);
}

static bool flash_timing(uint32_t timing)
{
    const uint32_t mask = FLASH_ACR_LATENCY | FLASH_ACR_WRHIGHFREQ;
    FLASH->ACR = (FLASH->ACR & ~mask) | timing;
    return clock_wait(&FLASH->ACR, mask, timing);
}

static bool start_hse(void)
{
    RCC->CR |= RCC_CR_HSEON;
    return clock_wait(&RCC->CR, RCC_CR_HSERDY, RCC_CR_HSERDY);
}

static bool stop_plls(void)
{
    RCC->CR &= ~(RCC_CR_PLL1ON | RCC_CR_PLL2ON | RCC_CR_PLL3ON);
    return clock_wait(&RCC->CR, RCC_CR_PLL1RDY | RCC_CR_PLL2RDY | RCC_CR_PLL3RDY, 0);
}

bool openfgbl_clocks_start(void)
{
    PWR->D3CR |= PWR_D3CR_VOS;
    if (!clock_wait(&PWR->D3CR, PWR_D3CR_VOSRDY, PWR_D3CR_VOSRDY) ||
        !flash_timing(FLASH_ACR_LATENCY_2WS | FLASH_ACR_WRHIGHFREQ_1) || !start_hse()) return false;

    /* Configure the shared HSE source and all dividers once, with PLLs off. */
    RCC->PLLCKSELR = RCC_PLLCKSELR_PLLSRC_HSE | (1u << RCC_PLLCKSELR_DIVM1_Pos) |
                      (1u << RCC_PLLCKSELR_DIVM2_Pos) | (2u << RCC_PLLCKSELR_DIVM3_Pos);
    RCC->PLL1DIVR = pll_dividers(25, 2, 25);  /* 400 MHz -> CPU 200, CAN 16 */
    RCC->PLL2DIVR = pll_dividers(18, 8, 2);   /* 288 MHz -> ADC 36 */
    RCC->PLL3DIVR = pll_dividers(40, 2, 4);   /* 320 MHz -> SPI5 80 */
    RCC->PLLCFGR = RCC_PLLCFGR_PLL1RGE_3 | RCC_PLLCFGR_PLL2RGE_3 | RCC_PLLCFGR_PLL3RGE_3 |
                   RCC_PLLCFGR_DIVP1EN | RCC_PLLCFGR_DIVQ1EN | RCC_PLLCFGR_DIVP2EN | RCC_PLLCFGR_DIVQ3EN;
    RCC->CR |= RCC_CR_PLL1ON;
    if (!clock_wait(&RCC->CR, RCC_CR_PLL1RDY, RCC_CR_PLL1RDY)) return false;

    /* HCLK 200 MHz, APB1 50 MHz, APB1 timers and other APBs 100 MHz. */
    RCC->D1CFGR = RCC_D1CFGR_D1PPRE_DIV2;
    RCC->D2CFGR = RCC_D2CFGR_D2PPRE1_DIV4 | RCC_D2CFGR_D2PPRE2_DIV2;
    RCC->D3CFGR = RCC_D3CFGR_D3PPRE_DIV2;
    RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_SW | RCC_CFGR_TIMPRE)) | RCC_CFGR_SW_PLL1;
    if (!clock_wait(&RCC->CFGR, RCC_CFGR_SWS, RCC_CFGR_SWS_PLL1)) {
        /* Cancel the request before recovery can stop PLL1. */
        RCC->CFGR &= ~RCC_CFGR_SW;
        return false;
    }
    __DSB();
    __ISB();
    return true;
}

static bool start_peripheral_pll(uint32_t enable, uint32_t ready)
{
    RCC->CR |= enable;
    if (openfgbl_wait_flag(&RCC->CR, ready)) return true;
    RCC->CR &= ~enable;
    (void)clock_wait(&RCC->CR, ready, 0);
    return false;
}

static bool plls_unavailable;

static bool can_uses_pll2(void)
{
    return (RCC->APB1HENR & RCC_APB1HENR_FDCANEN) &&
           (RCC->D2CCIP1R & RCC_D2CCIP1R_FDCANSEL) == RCC_D2CCIP1R_FDCANSEL_1;
}

bool openfgbl_adc_clock_start(void)
{
    if (plls_unavailable) return false;
    if (can_uses_pll2()) {
        if (!(RCC->CR & RCC_CR_PLL2RDY)) return false;
    } else if (!start_peripheral_pll(RCC_CR_PLL2ON, RCC_CR_PLL2RDY)) return false;
    /* APPL, the reset selector and the supply monitor all use PLL2P. */
    RCC->D3CCIPR &= ~RCC_D3CCIPR_ADCSEL;
    return true;
}

void openfgbl_adc_clock_stop(void)
{
    if (can_uses_pll2()) return;
    RCC->CR &= ~RCC_CR_PLL2ON;
    (void)clock_wait(&RCC->CR, RCC_CR_PLL2RDY, 0);
}

/* After reset the mux may still need edges from APPL's previous source.
 * Keep both inputs running during each transition (RM0433 8.5.10). */
static bool start_pll3q(void)
{
    return !plls_unavailable && (RCC->PLLCFGR & RCC_PLLCFGR_DIVQ3EN) &&
           start_peripheral_pll(RCC_CR_PLL3ON, RCC_CR_PLL3RDY);
}

uint32_t ble_uart_clock_start(void)
{
    /* APPL uses PLL3Q. Complete the reset transition to PCLK1 before
     * touching USART2, even if the selector already reads zero. */
    if (!start_pll3q()) return 0;
    RCC->D2CCIP2R &= ~RCC_D2CCIP2R_USART28SEL;
    return (RCC->CFGR & RCC_CFGR_SWS) == RCC_CFGR_SWS_PLL1 ? 50000000u : 32000000u;
}

void ble_uart_clock_release(void)
{
    /* USART2 is on PCLK1 after REACK/TEACK. SPI5 may still need PLL3Q. */
    if (RCC->APB2ENR & RCC_APB2ENR_SPI5EN) return;
    RCC->CR &= ~RCC_CR_PLL3ON;
    (void)clock_wait(&RCC->CR, RCC_CR_PLL3RDY, 0);
}

bool openfgbl_spi_clock_start(void)
{
    if (!start_pll3q()) return false;
    RCC->D2CCIP1R = (RCC->D2CCIP1R & ~RCC_D2CCIP1R_SPI45SEL) | RCC_D2CCIP1R_SPI45SEL_1;
    return true;
}

static uint8_t write_restriction;
static uint32_t fdcan_ready;

bool openfgbl_writes_ready(void)
{
    return !write_restriction;
}

bool openfgbl_service_clocks(void)
{
    /* A running 200 MHz profile can have active SPI5 and indicator timers.
     * Keep it intact on an OTA failure, including a failed return to HSI. */
    if ((RCC->CFGR & RCC_CFGR_SWS) == RCC_CFGR_SWS_PLL1) {
        RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL1;
        return clock_wait(&RCC->CFGR, RCC_CFGR_SWS, RCC_CFGR_SWS_PLL1);
    }
    if (!openfgbl_select_hsi()) return false;
    RCC->D1CFGR = RCC_D1CFGR_D1PPRE_DIV2;
    RCC->D2CFGR = RCC_D2CFGR_D2PPRE1_DIV2 | RCC_D2CFGR_D2PPRE2_DIV2;
    RCC->D3CFGR = RCC_D3CFGR_D3PPRE_DIV2;
    RCC->CFGR &= ~RCC_CFGR_TIMPRE;
    if (RCC->CR & RCC_CR_HSIDIV) {
        RCC->CR &= ~RCC_CR_HSIDIV;
        if (!clock_wait(&RCC->CR, RCC_CR_HSIDIVF, RCC_CR_HSIDIVF)) return false;
    }

    /* HCLK 64 MHz, APBs 32 MHz. Restore VOS3 after an unsuccessful
     * fast start. Keep CAN available for reads if timing cannot be verified. */
    if ((PWR->D3CR & PWR_D3CR_VOS) != PWR_D3CR_VOS_0) {
        PWR->D3CR = (PWR->D3CR & ~PWR_D3CR_VOS) | PWR_D3CR_VOS_0;
    }
    bool stable = clock_wait(&PWR->D3CR, PWR_D3CR_VOSRDY, PWR_D3CR_VOSRDY) &&
                  clock_wait(&PWR->CSR1, PWR_CSR1_ACTVOSRDY, PWR_CSR1_ACTVOSRDY);
    if (!flash_timing(FLASH_ACR_LATENCY_1WS | FLASH_ACR_WRHIGHFREQ_0))
        write_restriction = FGBL_DIAG_WRITE_TIMING;
    else if (!stable)
        write_restriction = FGBL_DIAG_WRITE_VOLTAGE;
    /* A stuck RDY bit prevents reprogramming the shared PLL registers.
     * Direct HSE can still supply CAN with all PLLs left alone. */
    plls_unavailable = !stop_plls();
    if (plls_unavailable) return true;

    /* A stalled switch from APPL can still need edges from PLL1Q.
     * After a direct HSE timeout, try locking PLL1 from HSI even
     * with HSERDY set. Both references give a 384 MHz VCO. */
    bool external = start_hse() && fdcan_ready != RCC_CR_HSERDY;
    uint32_t m = external ? 2u : 6u;
    uint32_t n = external ? 48u : 36u;
    RCC->PLLCKSELR = (external ? RCC_PLLCKSELR_PLLSRC_HSE : RCC_PLLCKSELR_PLLSRC_HSI) |
                     (m << RCC_PLLCKSELR_DIVM1_Pos) | (m << RCC_PLLCKSELR_DIVM2_Pos) |
                     (m << RCC_PLLCKSELR_DIVM3_Pos);
    RCC->PLL1DIVR = pll_dividers(n, 2, 24);
    RCC->PLL2DIVR = pll_dividers(n, 12, 24);  /* ADC 32, fallback CAN 16 */
    RCC->PLL3DIVR = pll_dividers(n, 2, 12);
    RCC->PLLCFGR = RCC_PLLCFGR_PLL1RGE_3 | RCC_PLLCFGR_PLL2RGE_3 | RCC_PLLCFGR_PLL3RGE_3 |
                   RCC_PLLCFGR_DIVQ1EN | RCC_PLLCFGR_DIVP2EN | RCC_PLLCFGR_DIVQ2EN | RCC_PLLCFGR_DIVQ3EN;
    return true;
}

void openfgbl_clock_diagnostics(FgblDiagnostics *report)
{
    report->cpu = (RCC->CFGR & RCC_CFGR_SWS) == RCC_CFGR_SWS_PLL1 ? FGBL_DIAG_CPU_PLL1P : FGBL_DIAG_CPU_HSI;
    if (fdcan_ready == RCC_CR_HSERDY) report->fdcan = FGBL_DIAG_FDCAN_HSE;
    else if (fdcan_ready & RCC_CR_PLL2RDY) report->fdcan = FGBL_DIAG_FDCAN_PLL2Q_HSI;
    else if (fdcan_ready & RCC_CR_PLL1RDY)
        report->fdcan = fdcan_ready & RCC_CR_HSIRDY ? FGBL_DIAG_FDCAN_PLL1Q_HSI : FGBL_DIAG_FDCAN_PLL1Q_HSE;
    report->write_gate = write_restriction;
}

bool openfgbl_fdcan_clock_ready(void)
{
    return fdcan_ready && (RCC->CR & fdcan_ready) == fdcan_ready;
}

bool openfgbl_fdcan_reclock_needed(void)
{
    /* A controller timeout with a live PLL clock only needs a CAN retry. */
    return !openfgbl_fdcan_clock_ready() || fdcan_ready == RCC_CR_HSERDY;
}

bool openfgbl_fdcan_clock_select(void)
{
    uint32_t source = 0;
    fdcan_ready = 0;
    if (plls_unavailable) {
        if (!start_hse()) return false;
    } else {
        bool internal = (RCC->PLLCKSELR & RCC_PLLCKSELR_PLLSRC) == RCC_PLLCKSELR_PLLSRC_HSI;
        if (!internal && !(RCC->CR & RCC_CR_HSERDY)) return false;
        RCC->CR |= RCC_CR_PLL1ON;
        if (clock_wait(&RCC->CR, RCC_CR_PLL1RDY, RCC_CR_PLL1RDY)) {
            source = RCC_D2CCIP1R_FDCANSEL_0;
            fdcan_ready = RCC_CR_PLL1RDY | (internal ? RCC_CR_HSIRDY : RCC_CR_HSERDY);
        } else if (!(RCC->CR & RCC_CR_HSERDY)) {
            /* A lost reference requires reselection before starting PLL2. */
            if (!internal) return false;
            RCC->CR |= RCC_CR_PLL2ON;
            if (!clock_wait(&RCC->CR, RCC_CR_PLL2RDY, RCC_CR_PLL2RDY)) return false;
            source = RCC_D2CCIP1R_FDCANSEL_1;
            fdcan_ready = RCC_CR_PLL2RDY | RCC_CR_HSIRDY;
        }
    }
    if (!source) fdcan_ready = RCC_CR_HSERDY;  /* Direct 16 MHz HSE. */
    RCC->D2CCIP1R = (RCC->D2CCIP1R & ~RCC_D2CCIP1R_FDCANSEL) | source;
    return openfgbl_fdcan_clock_ready();
}

bool openfgbl_clocks_handoff(void)
{
    /* Only the boot path jumps to APPL. ADC and TIM2 are stopped, and
     * SPI5 and FDCAN can only have been used on paths ending in reset. */
    if (!openfgbl_select_hsi() || !stop_plls()) return false;
    RCC->CR &= ~RCC_CR_HSEON;
    if (!clock_wait(&RCC->CR, RCC_CR_HSERDY, 0)) return false;
    RCC->D1CFGR = 0;
    RCC->D2CFGR = 0;
    RCC->D3CFGR = 0;

    /* RCC reset values used by SystemInit. Keep VOS1 and flash timing. */
    RCC->PLLCKSELR = 0x02020200u;
    RCC->PLLCFGR = 0x01ff0000u;
    RCC->PLL1DIVR = 0x01010280u;
    RCC->PLL2DIVR = 0x01010280u;
    RCC->PLL3DIVR = 0x01010280u;
    __DSB();
    __ISB();
    return true;
}
