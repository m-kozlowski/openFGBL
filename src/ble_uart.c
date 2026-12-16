#include "ble_uart.h"
#include "openfgbl/platform_stm32h753.h"
#include "stm32h753xx.h"

#define UART_ERRORS (USART_ISR_ORE | USART_ISR_NE | USART_ISR_FE | USART_ISR_PE)
#define DMA_ERRORS (DMA_HISR_TEIF4 | DMA_HISR_DMEIF4 | DMA_HISR_FEIF4)
#define DMA_CLEAR (DMA_HIFCR_CTCIF4 | DMA_HIFCR_CHTIF4 | DMA_HIFCR_CTEIF4 | DMA_HIFCR_CDMEIF4 | DMA_HIFCR_CFEIF4)

enum { USART2_RX_REQUEST = 43, BAUD = 921600, RX_SIZE = 8192 };
static volatile union {
    uint32_t words[RX_SIZE / 4];
    uint8_t bytes[RX_SIZE];
} rx __attribute__((section(".ble_rx"), aligned(32)));

static uint32_t next_reload, consumed;
static bool active;

static void uart_pin(GPIO_TypeDef *gpio, unsigned pin)
{
    unsigned shift = 2u * pin;
    gpio->AFR[0] = (gpio->AFR[0] & ~(15u << (4u * pin))) | (7u << (4u * pin));
    gpio->OTYPER &= ~(1u << pin);
    gpio->PUPDR &= ~(3u << shift);
    gpio->OSPEEDR &= ~(3u << shift);
    gpio->MODER = (gpio->MODER & ~(3u << shift)) | (2u << shift);
}

static bool start_rx(void)
{
    /* Initialize SRAM2 ECC with full words before byte-wide DMA writes. */
    for (unsigned i = 0; i < RX_SIZE / 4; i++) rx.words[i] = 0;
    next_reload = RX_SIZE;
    consumed = 0;
    DMA1->HIFCR = DMA_CLEAR;
    DMAMUX1_ChannelStatus->CFR = DMAMUX_CFR_CSOF4;
    DMAMUX1_Channel4->CCR = USART2_RX_REQUEST;
    DMA1_Stream4->CR = DMA_SxCR_MINC | DMA_SxCR_CIRC;
    DMA1_Stream4->FCR = 0;
    DMA1_Stream4->PAR = (uintptr_t)&USART2->RDR;
    DMA1_Stream4->M0AR = (uintptr_t)rx.bytes;
    DMA1_Stream4->NDTR = RX_SIZE;
    __DSB();
    DMA1_Stream4->CR |= DMA_SxCR_EN;
    __DSB();
    if (!(DMA1_Stream4->CR & DMA_SxCR_EN) || DMAMUX1_Channel4->CCR != USART2_RX_REQUEST) return false;
    USART2->CR3 |= USART_CR3_DMAR;
    return true;
}

void ble_uart_stop(void)
{
    if (!active) return;
    active = false;
    GPIOE->BSRR = GPIO_BSRR_BR1;
    USART2->CR3 &= ~USART_CR3_DMAR;
    USART2->CR1 = 0;
    RCC->APB1LENR &= ~RCC_APB1LENR_USART2EN;
    DMA1_Stream4->CR &= ~DMA_SxCR_EN;
    uint32_t start = openfgbl_millis();
    while (DMA1_Stream4->CR & DMA_SxCR_EN) {
        if (openfgbl_millis() - start >= 10u) return;
    }
    DMA1->HIFCR = DMA_CLEAR;
    DMAMUX1_Channel4->CCR = 0;
    DMAMUX1_ChannelStatus->CFR = DMAMUX_CFR_CSOF4;
    __DSB();
    RCC->AHB1ENR &= ~RCC_AHB1ENR_DMA1EN;
    RCC->AHB2ENR &= ~RCC_AHB2ENR_SRAM2EN;
}

bool ble_uart_start(void)
{
    if (active || (SCB->CCR & SCB_CCR_DC_Msk)) return false;
    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOAEN | RCC_AHB4ENR_GPIODEN | RCC_AHB4ENR_GPIOEEN;
    (void)RCC->AHB4ENR;
    GPIOE->BSRR = GPIO_BSRR_BR1;  /* Hold the radio in reset. */
    GPIOE->OTYPER &= ~GPIO_OTYPER_OT1;
    GPIOE->PUPDR &= ~GPIO_PUPDR_PUPD1;
    GPIOE->MODER = (GPIOE->MODER & ~GPIO_MODER_MODE1) | GPIO_MODER_MODE1_0;

    RCC->AHB2ENR |= RCC_AHB2ENR_SRAM2EN;
    RCC->AHB1ENR |= RCC_AHB1ENR_DMA1EN;
    (void)RCC->AHB2ENR;
    (void)RCC->AHB1ENR;
    if (DMA1_Stream4->CR & DMA_SxCR_EN) return false;
    uint32_t clock = ble_uart_clock_start();
    if (!clock) return false;
    active = true;
    uart_pin(GPIOA, 1);  /* RTS */
    uart_pin(GPIOA, 2);  /* TX */
    uart_pin(GPIOD, 3);  /* CTS */
    uart_pin(GPIOD, 6);  /* RX */
    RCC->APB1LENR |= RCC_APB1LENR_USART2EN;
    (void)RCC->APB1LENR;
    RCC->APB1LRSTR |= RCC_APB1LRSTR_USART2RST;
    RCC->APB1LRSTR &= ~RCC_APB1LRSTR_USART2RST;
    USART2->CR3 = USART_CR3_RTSE | USART_CR3_CTSE;
    USART2->BRR = (clock + BAUD / 2) / BAUD;
    USART2->CR1 = USART_CR1_FIFOEN | USART_CR1_RE | USART_CR1_TE | USART_CR1_UE;
    bool ready = openfgbl_wait_flag(&USART2->ISR, USART_ISR_REACK) &&
                 openfgbl_wait_flag(&USART2->ISR, USART_ISR_TEACK);
    ble_uart_clock_release();
    if (!ready) goto fail;
    uint32_t start = openfgbl_millis();
    while (openfgbl_millis() - start < 20u) {}
    USART2->RQR = USART_RQR_RXFRQ;
    USART2->ICR = USART_ICR_ORECF | USART_ICR_NECF | USART_ICR_FECF | USART_ICR_PECF;
    if (!start_rx()) goto fail;
    GPIOE->BSRR = GPIO_BSRR_BS1;
    return true;

fail:
    ble_uart_stop();
    return false;
}

int ble_uart_read(void)
{
    if (!active || (USART2->ISR & UART_ERRORS) || !(DMA1_Stream4->CR & DMA_SxCR_EN) ||
        (DMAMUX1_ChannelStatus->CSR & DMAMUX_CSR_SOF4)) return -2;

    /* With one request in flight DMA can wrap once while flash is busy.
     * Sample NDTR on the same side of the reload as the completion flag. */
    for (unsigned i = 0; i < 8; i++) {
        uint32_t flags = DMA1->HISR;
        uint32_t remaining = DMA1_Stream4->NDTR;
        if (!remaining || ((flags ^ DMA1->HISR) & DMA_HISR_TCIF4)) continue;
        if ((flags & DMA_ERRORS) || remaining > RX_SIZE) return -2;
        if (flags & DMA_HISR_TCIF4) {
            DMA1->HIFCR = DMA_HIFCR_CTCIF4;
            __DSB();
            next_reload += RX_SIZE;
        }
        uint32_t count = next_reload - remaining - consumed;
        if (count >= RX_SIZE) return -2;
        if (!count) return -1;
        __DMB();
        return rx.bytes[consumed++ % RX_SIZE];
    }
    return -2;
}

bool ble_uart_write(const uint8_t *data, uint16_t size)
{
    if (!active) return false;
    openfgbl_watchdog_refresh();
    uint32_t start = openfgbl_millis();
    for (unsigned i = 0; i < size; i++) {
        while (!(USART2->ISR & USART_ISR_TXE_TXFNF)) {
            if (openfgbl_millis() - start >= 1000u) return false;
        }
        USART2->TDR = data[i];
    }
    return true;
}
