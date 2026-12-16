#include "openfgbl/service_fdcan.h"

#include "stm32h753xx.h"
#include "openfgbl/platform_stm32h753.h"
#include <fgbl/fdcan.h>
#include "openfgbl/diagnostics.h"

static uint32_t millis(void *context)
{
    (void)context;
    return openfgbl_millis();
}

static void housekeeping(void *context)
{
    (void)context;
    openfgbl_watchdog_refresh();
    openfgbl_service_supply_poll();
}

/* SWD snapshot before a retry resets the peripheral. */
static volatile struct {
    volatile uint32_t *reg;
    uint32_t mask;
    uint32_t expected;
    uint32_t observed;
    uint32_t rcc_cr;
    uint32_t d2ccip1r;
    uint32_t ccfg;
} openfgbl_fdcan_first_timeout;

static uint8_t init_failures, first_timeout;

void openfgbl_fdcan_diagnostics(FgblDiagnostics *report)
{
    report->init_failures = init_failures;
    report->first_timeout = first_timeout;
}

static void record_timeout(int phase)
{
    if (openfgbl_fdcan_first_timeout.reg) return;
    first_timeout = (uint8_t)-phase;
    volatile uint32_t *reg = phase == FGBL_FDCAN_WAIT_TX ? &FDCAN1->TXBRP : &FDCAN1->CCCR;
    uint32_t mask = phase == FGBL_FDCAN_WAIT_TX ? 1u :
                    phase == FGBL_FDCAN_WAIT_CSA ? FDCAN_CCCR_CSA :
                    phase == FGBL_FDCAN_WAIT_CCE ? FDCAN_CCCR_CCE : FDCAN_CCCR_INIT;
    openfgbl_fdcan_first_timeout.mask = mask;
    openfgbl_fdcan_first_timeout.expected =
        phase == FGBL_FDCAN_WAIT_INIT || phase == FGBL_FDCAN_WAIT_CCE ? mask : 0;
    openfgbl_fdcan_first_timeout.observed = *reg;
    openfgbl_fdcan_first_timeout.rcc_cr = RCC->CR;
    openfgbl_fdcan_first_timeout.d2ccip1r = RCC->D2CCIP1R;
    if (reg == &FDCAN1->CCCR) openfgbl_fdcan_first_timeout.ccfg = FDCAN_CCU->CCFG;
    openfgbl_fdcan_first_timeout.reg = reg;
}

static int send(void *context, const uint8_t *frame, uint8_t length)
{
    int result = fgbl_fdcan_send(context, frame, length);
    if (result == FGBL_FDCAN_WAIT_TX) record_timeout(result);
    return result;
}

bool openfgbl_service_entry_requested(void)
{
    uint32_t ahb4 = RCC->AHB4ENR;
    RCC->AHB4ENR = ahb4 | (1u << 5);
    (void)RCC->AHB4ENR;
    uint32_t mode = GPIOF->MODER;
    uint32_t pull = GPIOF->PUPDR;
    GPIOF->MODER = mode & ~(3u << 26);
    GPIOF->PUPDR = (pull & ~(3u << 26)) | (1u << 26);
    for (volatile unsigned i = 0; i < 255; i++) {
    }
    uint32_t sampled = GPIOF->IDR | GPIOF->IDR;
    GPIOF->PUPDR = pull;
    GPIOF->MODER = mode;
    RCC->AHB4ENR = ahb4;
    if ((sampled & (1u << 13)) == 0) {
        return true;
    }

    ahb4 = RCC->AHB4ENR;
    RCC->AHB4ENR = ahb4 | 1u;
    (void)RCC->AHB4ENR;
    mode = GPIOA->MODER;
    pull = GPIOA->PUPDR;
    GPIOA->MODER = mode & ~(3u << 22);
    GPIOA->PUPDR = pull & ~(3u << 22);
    uint32_t previous = GPIOA->IDR & (1u << 11);
    unsigned edges = 0;
    for (unsigned i = 0; i < 65535u && edges < 8u; i++) {
        uint32_t current = GPIOA->IDR & (1u << 11);
        if (current != previous && current == 0) {
            edges++;
        }
        previous = current;
    }
    GPIOA->PUPDR = pull;
    GPIOA->MODER = mode;
    RCC->AHB4ENR = ahb4;
    return edges == 8u;
}

/* Release the kernel mux while the old input still runs, including
 * before RESET when the next user may never start PLL2Q. */
void openfgbl_fdcan_stop(void)
{
    RCC->APB1HENR &= ~RCC_APB1HENR_FDCANEN;
    (void)RCC->APB1HENR;
    __DSB();
}

int openfgbl_fdcan_init(FgblServiceIo *io)
{
    *io = (FgblServiceIo){
        .receive = fgbl_fdcan_receive,
        .send = send,
        .millis = millis,
        .housekeeping = housekeeping,
        .context = io,
    };
    openfgbl_fdcan_stop();
    if (!openfgbl_fdcan_clock_select()) {
        if (init_failures < UINT8_MAX) init_failures++;
        return -1;
    }
    RCC->APB1HENR |= RCC_APB1HENR_FDCANEN;
    (void)RCC->APB1HENR;
    RCC->APB1HRSTR |= RCC_APB1HRSTR_FDCANRST;
    uint32_t start = openfgbl_millis();
    while (openfgbl_millis() - start < 2u) openfgbl_watchdog_refresh();
    RCC->APB1HRSTR &= ~RCC_APB1HRSTR_FDCANRST;
    (void)RCC->APB1HRSTR;
    bool internal = (RCC->D2CCIP1R & RCC_D2CCIP1R_FDCANSEL) &&
                    (RCC->PLLCKSELR & RCC_PLLCKSELR_PLLSRC) == RCC_PLLCKSELR_PLLSRC_HSI;
    int result = fgbl_fdcan_init(io, internal);
    if (result) {
        if (init_failures < UINT8_MAX) init_failures++;
        record_timeout(result);
    }
    return result;
}
