#include "openfgbl/platform_stm32h753.h"
#include <fgbl/storage.h>
#include "stm32h753xx.h"
#include "timer_stm32h753.h"

void openfgbl_watchdog_refresh(void)
{
    IWDG1->KR = 0xaaaau;
}

void openfgbl_watchdog_set_ota(bool ota)
{
    IWDG1->KR = 0x5555u;
    IWDG1->PR = 6;  /* LSI / 256, nominally 125 Hz. */
    IWDG1->RLR = ota ? 249u : 2499u;
    while (IWDG1->SR != 0) {}
    openfgbl_watchdog_refresh();
}

bool openfgbl_platform_init(void)
{
    /* Keep APB4 below the VOS3 limit before enabling the RTC interface. */
    RCC->D3CFGR = RCC_D3CFGR_D3PPRE_DIV2;

    if (CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) {
        DBGMCU->APB4FZ1 |= DBGMCU_APB4FZ1_DBG_IWDG1;
    }
    bool hardware = (FLASH->OPTSR_CUR & FLASH_OPTSR_IWDG1_SW) == 0;
    if (!hardware) IWDG1->KR = 0xccccu;
    openfgbl_watchdog_set_ota(false);
    return hardware;
}

static uint32_t timer_ms;

int openfgbl_timer_start(void)
{
    RCC->APB1LENR |= RCC_APB1LENR_TIM2EN;
    (void)RCC->APB1LENR;
    if (!openfgbl_d2_ready()) return 0;
    (void)TIM2->CR1;
    RCC->APB1LRSTR |= RCC_APB1LRSTR_TIM2RST;
    RCC->APB1LRSTR &= ~RCC_APB1LRSTR_TIM2RST;
    timer_ms = 0;
    uint32_t timer_khz = (RCC->CFGR & RCC_CFGR_SWS) == RCC_CFGR_SWS_PLL1 ? 100000u : 64000u;
    TIM2->PSC = timer_khz / TIMER_TICKS_PER_MS - 1u;
    TIM2->ARR = UINT32_MAX;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->CR1 = TIM_CR1_CEN;
    for (unsigned i = 0; i < 200000u; i++) {
        if (TIM2->CNT != 0) return 1;
    }
    return 0;
}

uint32_t openfgbl_millis(void)
{
    /* Subtract in ticks before dividing so a CNT wrap preserves elapsed
     * time. Count only whole milliseconds, carrying any odd tick forward. */
    uint32_t elapsed = TIM2->CNT - timer_ms * TIMER_TICKS_PER_MS;
    timer_ms += elapsed / TIMER_TICKS_PER_MS;
    return timer_ms;
}

static void power_led_start(uint32_t phase_ticks)
{
    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOBEN;
    RCC->APB1LENR |= RCC_APB1LENR_TIM4EN;
    (void)RCC->APB1LENR;
    RCC->APB1LRSTR |= RCC_APB1LRSTR_TIM4RST;
    RCC->APB1LRSTR &= ~RCC_APB1LRSTR_TIM4RST;

    TIM4->PSC = TIM2->PSC;
    TIM4->CR1 = TIM_CR1_ARPE | TIM_CR1_URS;  /* Only overflow sets UIF. */
    TIM4->CCMR1 = (6u << TIM_CCMR1_OC1M_Pos) | TIM_CCMR1_OC1PE |
                  (7u << TIM_CCMR1_OC2M_Pos) | TIM_CCMR1_OC2PE;

    /* Latch one dark phase, then alternate PB6 (white) and PB7 (green)
       in hardware, including during flash erases. */
    TIM4->ARR = phase_ticks - 1u;
    TIM4->CCR1 = 0;
    TIM4->CCR2 = phase_ticks;
    TIM4->EGR = TIM_EGR_UG;
    TIM4->ARR = 2u * phase_ticks - 1u;
    TIM4->CCR1 = phase_ticks;
    TIM4->CCER = TIM_CCER_CC1E | TIM_CCER_CC2E;

    GPIOB->OTYPER &= ~(GPIO_OTYPER_OT6 | GPIO_OTYPER_OT7);
    GPIOB->OSPEEDR &= ~(GPIO_OSPEEDR_OSPEED6 | GPIO_OSPEEDR_OSPEED7);
    GPIOB->PUPDR &= ~(GPIO_PUPDR_PUPD6 | GPIO_PUPDR_PUPD7);
    GPIOB->AFR[0] = (GPIOB->AFR[0] & ~(GPIO_AFRL_AFSEL6 | GPIO_AFRL_AFSEL7)) |
                    (2u << GPIO_AFRL_AFSEL6_Pos) | (2u << GPIO_AFRL_AFSEL7_Pos);
    GPIOB->MODER = (GPIOB->MODER & ~(GPIO_MODER_MODE6 | GPIO_MODER_MODE7)) |
                   GPIO_MODER_MODE6_1 | GPIO_MODER_MODE7_1;
    TIM4->CR1 |= TIM_CR1_CEN;
}

void openfgbl_service_led_start(void)
{
    /* A failed erase or write can leave the OTA backlight on. */
    if (RCC->APB1LENR & RCC_APB1LENR_TIM13EN) TIM13->CCR1 = 0;
    power_led_start(1000u * TIMER_TICKS_PER_MS);
}

void openfgbl_ota_activity(bool active)
{
    if (!active) {
        /* Hold the last colour and keep the LCD lit during the final CRC. */
        TIM4->CR1 &= ~TIM_CR1_CEN;
        return;
    }

    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOFEN;
    RCC->APB1LENR |= RCC_APB1LENR_TIM13EN;
    (void)RCC->APB1LENR;
    RCC->APB1LRSTR |= RCC_APB1LRSTR_TIM13RST;
    RCC->APB1LRSTR &= ~RCC_APB1LRSTR_TIM13RST;

    /* 100 MHz / 7 / 65536 gives the stock backlight PWM near 218 Hz. */
    TIM13->PSC = 6;
    TIM13->ARR = UINT16_MAX;
    TIM13->CCMR1 = (6u << TIM_CCMR1_OC1M_Pos) | TIM_CCMR1_OC1PE;
    TIM13->CCR1 = UINT16_MAX;
    TIM13->EGR = TIM_EGR_UG;
    TIM13->CCER = TIM_CCER_CC1E;
    TIM13->CR1 = TIM_CR1_CEN;

    GPIOF->OTYPER &= ~GPIO_OTYPER_OT8;
    GPIOF->OSPEEDR &= ~GPIO_OSPEEDR_OSPEED8;
    GPIOF->PUPDR &= ~GPIO_PUPDR_PUPD8;
    GPIOF->AFR[1] = (GPIOF->AFR[1] & ~GPIO_AFRH_AFSEL8) | (9u << GPIO_AFRH_AFSEL8_Pos);
    GPIOF->MODER = (GPIOF->MODER & ~GPIO_MODER_MODE8) | GPIO_MODER_MODE8_1;
    power_led_start(1000u * TIMER_TICKS_PER_MS);
}

void openfgbl_ota_image_error(void)
{
    const uint32_t phase_ticks = 250u * TIMER_TICKS_PER_MS;
    /* A missing volume or a short update can leave both LEDs dark. */
    if (!(RCC->APB1LENR & RCC_APB1LENR_TIM4EN) || !(TIM4->SR & TIM_SR_UIF)) {
        power_led_start(phase_ticks);
        return;
    }

    /* Resume from the colour held for the final CRC. */
    bool white = TIM4->CNT < TIM4->CCR1;
    TIM4->ARR = 2u * phase_ticks - 1u;
    TIM4->CCR1 = phase_ticks;
    TIM4->CCR2 = phase_ticks;
    TIM4->EGR = TIM_EGR_UG;
    TIM4->CNT = white ? 0u : phase_ticks;
    TIM4->CR1 |= TIM_CR1_CEN;
}

static inline __attribute__((always_inline)) void restore_swd_pins(void)
{
    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOAEN;
    (void)RCC->AHB4ENR;
    GPIOA->AFR[1] &= ~(GPIO_AFRH_AFSEL13 | GPIO_AFRH_AFSEL14);
    GPIOA->PUPDR = (GPIOA->PUPDR & ~(GPIO_PUPDR_PUPD13 | GPIO_PUPDR_PUPD14)) |
                   GPIO_PUPDR_PUPD13_0 | GPIO_PUPDR_PUPD14_1;
    GPIOA->OSPEEDR |= GPIO_OSPEEDR_OSPEED13 | GPIO_OSPEEDR_OSPEED14;
    GPIOA->MODER = (GPIOA->MODER & ~(GPIO_MODER_MODE13 | GPIO_MODER_MODE14)) |
                   GPIO_MODER_MODE13_1 | GPIO_MODER_MODE14_1;
    __DSB();
}

void openfgbl_restore_swd_pins(void)
{
    restore_swd_pins();
}

/* RSS has closed FGBL and the DTCM runtime has been erased. Only the
 * core and D3 are needed to keep SWD available and signal the failure. */
__attribute__((section(".rescue_code"), noreturn))
void openfgbl_rescue_entry(void)
{
    __disable_irq();
    SCB->VTOR = FGBL_SRAM_BASE;
    __DSB();
    __ISB();
    restore_swd_pins();
    DBGMCU->APB4FZ1 |= DBGMCU_APB4FZ1_DBG_IWDG1;

    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOBEN;
    (void)RCC->AHB4ENR;
    uint32_t lights = GPIO_BSRR_BS6 | GPIO_BSRR_BR7;
    GPIOB->BSRR = lights;
    GPIOB->OTYPER &= ~(GPIO_OTYPER_OT6 | GPIO_OTYPER_OT7);
    GPIOB->PUPDR &= ~(GPIO_PUPDR_PUPD6 | GPIO_PUPDR_PUPD7);
    GPIOB->MODER = (GPIOB->MODER & ~(GPIO_MODER_MODE6 | GPIO_MODER_MODE7)) |
                   GPIO_MODER_MODE6_0 | GPIO_MODER_MODE7_0;

    /* Four core-clock intervals per 250 ms phase fit the 24-bit reload. */
    SysTick->LOAD = ((RCC->CFGR & RCC_CFGR_SWS) == RCC_CFGR_SWS_PLL1 ? 12500000u : 4000000u) - 1u;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    for (;;) {
        for (unsigned ticks = 0; ticks < 4;) {
            IWDG1->KR = 0xaaaau;
            if (SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) ticks++;
        }
        lights = __ROR(lights, 16);
        GPIOB->BSRR = lights;
    }
}

void openfgbl_backup_enable(void)
{
    RCC->APB4ENR |= RCC_APB4ENR_RTCAPBEN;
    (void)RCC->APB4ENR;
    PWR->CR1 |= PWR_CR1_DBP;
    (void)PWR->CR1;
    if (PWR->CR3 & PWR_CR3_VBE) PWR->CR3 &= ~PWR_CR3_VBE;
}

uint32_t openfgbl_backup_read(unsigned slot)
{
    return *(volatile uint32_t *)((uintptr_t)&RTC->BKP0R + 4u * slot);
}

void openfgbl_backup_write(unsigned slot, uint32_t value)
{
    *(volatile uint32_t *)((uintptr_t)&RTC->BKP0R + 4u * slot) = value;
    __DSB();
}

void openfgbl_system_reset(void)
{
    NVIC_SystemReset();
}
