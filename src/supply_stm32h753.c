#include "openfgbl/platform_stm32h753.h"
#include "supply_stm32h753.h"
#include "openfgbl/diagnostics.h"

SupplyMonitor openfgbl_supply;
static uint32_t gpio_clock, mode, pull;

static bool adc_wait(volatile uint32_t *reg, uint32_t mask, uint32_t expected, uint32_t timeout)
{
    uint32_t start = openfgbl_millis();
    while ((*reg & mask) != expected) {
        if (openfgbl_millis() - start >= timeout) return false;
    }
    return true;
}

static void settle(void)
{
    /* At least one full millisecond even when starting just before a tick. */
    uint32_t start = openfgbl_millis();
    while (openfgbl_millis() - start < 2u) {}
}

static void reset_adc(void)
{
    RCC->AHB1RSTR |= RCC_AHB1RSTR_ADC12RST;
    RCC->AHB1RSTR &= ~RCC_AHB1RSTR_ADC12RST;
}

static bool adc_start(void)
{
    if (!openfgbl_adc_clock_start()) return false;
    gpio_clock = RCC->AHB4ENR & RCC_AHB4ENR_GPIOBEN;
    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOBEN;
    RCC->AHB1ENR |= RCC_AHB1ENR_ADC12EN;
    (void)RCC->AHB1ENR;
    openfgbl_supply = (SupplyMonitor){.active = true, .minimum = INT32_MAX};
    mode = GPIOB->MODER & GPIO_MODER_MODE0;
    pull = GPIOB->PUPDR & GPIO_PUPDR_PUPD0;
    GPIOB->MODER |= GPIO_MODER_MODE0;
    GPIOB->PUPDR &= ~GPIO_PUPDR_PUPD0;

    reset_adc();
    ADC2->CR = 0;
    ADC2->CR = ADC_CR_ADVREGEN;
    settle();
    /* Program the common clock after regulator startup and check it before
     * calibration. PLL2P / 4 gives 8 or 9 MHz, halved on rev V. */
    ADC12_COMMON->CCR = ADC_CCR_PRESC_1;
    if ((ADC12_COMMON->CCR & (ADC_CCR_CKMODE | ADC_CCR_PRESC)) != ADC_CCR_PRESC_1) return false;
    ADC2->CFGR = ADC_CFGR_RES_1;  /* Single 12-bit conversion, software start. */
    ADC2->PCSEL = ADC_PCSEL_PCSEL_9;
    ADC2->SMPR1 = ADC_SMPR1_SMP9_2;  /* Allow 32.5 cycles for the divider to settle. */
    ADC2->SQR1 = 9u << ADC_SQR1_SQ1_Pos;
    ADC2->CR |= ADC_CR_ADCALLIN | ADC_CR_ADCAL;
    /* Full calibration takes 165010 ADC cycles, about 42 ms at 4 MHz. */
    if (!adc_wait(&ADC2->CR, ADC_CR_ADCAL, 0, 250u)) return false;
    settle();
    ADC2->CR |= ADC_CR_ADEN;
    return adc_wait(&ADC2->ISR, ADC_ISR_ADRDY, ADC_ISR_ADRDY, 100u);
}

int openfgbl_supply_read(void)
{
    supply_sample();
    int minimum = openfgbl_supply.minimum;
    openfgbl_supply.minimum = INT32_MAX;
    return minimum;
}

static void adc_stop(void)
{
    if (!openfgbl_supply.active) return;
    reset_adc();
    RCC->AHB1ENR &= ~RCC_AHB1ENR_ADC12EN;
    (void)RCC->AHB1ENR;
    openfgbl_adc_clock_stop();
    GPIOB->MODER = (GPIOB->MODER & ~GPIO_MODER_MODE0) | mode;
    GPIOB->PUPDR = (GPIOB->PUPDR & ~GPIO_PUPDR_PUPD0) | pull;
    if (!gpio_clock && !(RCC->APB1LENR & RCC_APB1LENR_TIM4EN)) RCC->AHB4ENR &= ~RCC_AHB4ENR_GPIOBEN;
    openfgbl_supply.active = false;
}

bool openfgbl_supply_start(void)
{
    return openfgbl_timer_start() && adc_start();
}

void openfgbl_supply_stop(void)
{
    if (!openfgbl_supply.active) return;
    adc_stop();
    RCC->APB1LRSTR |= RCC_APB1LRSTR_TIM2RST;
    RCC->APB1LRSTR &= ~RCC_APB1LRSTR_TIM2RST;
    RCC->APB1LENR &= ~RCC_APB1LENR_TIM2EN;
}

/* Service owns TIM2 throughout. Latch dips during transfers and readback. */
static bool need_stable_supply;
static uint32_t last_sample;

void openfgbl_service_supply_poll(void)
{
    if (!openfgbl_supply.service) return;
    uint32_t now = openfgbl_millis();
    if (now == last_sample) return;
    last_sample = now;
    supply_sample();
}

void openfgbl_service_supply_stop(void)
{
    if (!openfgbl_supply.service) return;
    if (openfgbl_supply.minimum < OPENFGBL_SUPPLY_MIN) need_stable_supply = true;
    openfgbl_supply.service = false;
    adc_stop();
}

void openfgbl_supply_diagnostics(FgblDiagnostics *report)
{
    /* A diagnostic sample must not consume a previous dip, grant a
     * stability window or leave an idle ADC running. */
    if (openfgbl_supply.service && openfgbl_supply.minimum < 0) openfgbl_service_supply_stop();
    bool borrowed = !openfgbl_supply.service;
    report->supply_adc = UINT16_MAX;
    if (!borrowed || adc_start()) {
        int prior = openfgbl_supply.minimum;
        openfgbl_supply.minimum = INT32_MAX;
        supply_sample();
        int sample = openfgbl_supply.minimum;
        if (sample >= 0) report->supply_adc = sample;
        if (prior < sample) openfgbl_supply.minimum = prior;
        if (openfgbl_supply.minimum < OPENFGBL_SUPPLY_MIN) need_stable_supply = true;
        if (sample < 0) openfgbl_service_supply_stop();
    }
    if (borrowed) adc_stop();
    if (report->write_gate) return;
    if (report->supply_adc == UINT16_MAX) report->write_gate = FGBL_DIAG_WRITE_ADC;
    else if (report->supply_adc < OPENFGBL_SUPPLY_MIN) report->write_gate = FGBL_DIAG_WRITE_LOW;
    else if (need_stable_supply) report->write_gate = FGBL_DIAG_WRITE_WAIT;
    else report->write_gate = FGBL_DIAG_WRITE_READY;
}

bool openfgbl_service_supply_ready(void *context)
{
    (void)context;
    if (!openfgbl_writes_ready()) return false;
    if (!openfgbl_supply.service) {
        if (!adc_start()) {
            adc_stop();
            return false;
        }
        openfgbl_supply.service = true;
    }
    uint32_t start = openfgbl_millis(), stable_since = start;
    bool good = false;
    for (;;) {
        int sample = openfgbl_supply_read();
        if (sample < 0) {
            need_stable_supply = true;
            openfgbl_service_supply_stop();
            return false;
        }
        last_sample = openfgbl_millis();
        if (sample < OPENFGBL_SUPPLY_MIN) {
            need_stable_supply = true;
            good = false;
        } else {
            if (!good) stable_since = last_sample;
            good = true;
            if (!need_stable_supply || last_sample - stable_since >= OPENFGBL_SUPPLY_STABLE_MS) {
                need_stable_supply = false;
                return true;
            }
        }
        /* Return to CAN on persistent undervoltage. A later request
         * still needs a continuous window of good readings. */
        if (last_sample - start >= 250u) return false;
        while (openfgbl_millis() == last_sample) {}
        openfgbl_watchdog_refresh();
    }
}
