#include "ble_random.h"
#include "openfgbl/platform_stm32h753.h"
#include "stm32h753xx.h"

#include <string.h>

#define RNG_ERRORS (RNG_SR_CECS | RNG_SR_SECS | RNG_SR_CEIS | RNG_SR_SEIS)

static bool collect(uint8_t out[32])
{
    /* Use the first sample only for the consecutive-word check. */
    volatile uint32_t previous = 0;
    unsigned i;
    for (i = 0; i < 9; i++) {
        if (!openfgbl_wait_flag(&RNG->SR, RNG_SR_DRDY | RNG_ERRORS) ||
            (RNG->SR & (RNG_SR_DRDY | RNG_ERRORS)) != RNG_SR_DRDY) break;

        /* A seed error between the status and data reads can return zero
         * (RM0433, RNG operation). Reject the entire secret on any error. */
        uint32_t word = RNG->DR;
        if (!word || word == previous || (RNG->SR & RNG_ERRORS)) break;
        previous = word;
        if (i) {
            for (unsigned j = 0; j < 4; j++) *out++ = (uint8_t)(word >> (8 * j));
        }
    }
    previous = 0;
    return i == 9;
}

static void reset_rng(void)
{
    RCC->AHB2RSTR |= RCC_AHB2RSTR_RNGRST;
    RCC->AHB2RSTR &= ~RCC_AHB2RSTR_RNGRST;
    (void)RCC->AHB2RSTR;
    __DSB();
}

bool ble_random(uint8_t out[32])
{
    /* APPL, reset and both service profiles select HSI48. Leave the mux
     * alone and keep the clock error detector enabled at both HCLKs. */
    bool ok = false;
    bool running = (RCC->CR & RCC_CR_HSI48ON) != 0;
    if ((RCC->D2CCIP2R & RCC_D2CCIP2R_RNGSEL) || (RCC->AHB2ENR & RCC_AHB2ENR_RNGEN)) goto done;

    RCC->CR |= RCC_CR_HSI48ON;
    if (openfgbl_wait_flag(&RCC->CR, RCC_CR_HSI48RDY)) {
        RCC->AHB2ENR |= RCC_AHB2ENR_RNGEN;
        (void)RCC->AHB2ENR;
        reset_rng();
        /* The first write after reset can leave RNGEN clear. Retry the
         * enable once, before reading any samples or accepting a key. */
        RNG->CR = RNG_CR_RNGEN;
        if (!(RNG->CR & RNG_CR_RNGEN)) {
            uint32_t start = openfgbl_millis();
            while (openfgbl_millis() == start) {}
            RNG->CR = RNG_CR_RNGEN;
        }
        ok = (RNG->CR & RNG_CR_RNGEN) && collect(out);
        RNG->CR = 0;
        /* Disabling generation alone retains unread conditioned words. */
        reset_rng();
        RCC->AHB2ENR &= ~RCC_AHB2ENR_RNGEN;
    }
    if (!running) RCC->CR &= ~RCC_CR_HSI48ON;

done:
    if (!ok) memset(out, 0, 32);
    return ok;
}
