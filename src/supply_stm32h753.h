#ifndef OPENFGBL_SUPPLY_STM32H753_H
#define OPENFGBL_SUPPLY_STM32H753_H

#include <stdbool.h>
#include "stm32h753xx.h"
#include "timer_stm32h753.h"

typedef struct {
    bool active;
    bool service;
    int minimum;
} SupplyMonitor;

extern SupplyMonitor openfgbl_supply;

/* Inline so the busy-bank loop remains a leaf in DTCM. Record a dip or
 * timeout here and let the next idle checkpoint decide how to proceed. */
static inline __attribute__((always_inline)) void supply_sample(void)
{
    if (!openfgbl_supply.active || openfgbl_supply.minimum < 0) return;
    ADC2->CR |= ADC_CR_ADSTART;
    uint32_t start = TIM2->CNT;
    while (!(ADC2->ISR & ADC_ISR_EOC)) {
        if (TIM2->CNT - start >= 100u * TIMER_TICKS_PER_MS) {
            openfgbl_supply.minimum = -1;
            return;
        }
    }
    int sample = (int)ADC2->DR;
    if (sample < openfgbl_supply.minimum) openfgbl_supply.minimum = sample;
}

#endif
