#ifndef OPENFGBL_TIMER_STM32H753_H
#define OPENFGBL_TIMER_STM32H753_H

/* Half-millisecond ticks fit the 16-bit TIM2/TIM4 prescalers at
 * both 100 MHz (normal boot) and 64 MHz (independent service). */
#define TIMER_TICKS_PER_MS 2u

#endif
