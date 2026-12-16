#include "openfgbl/nor_stm32h753.h"

#include "openfgbl/platform_stm32h753.h"
#include <fgbl/storage.h>
#include "stm32h753xx.h"

#define PAGE_SIZE FGBL_NOR_PAGE_SIZE
#define NOR_BUSY 0x01u
#define NOR_WEL 0x02u
#define NOR_BP 0x3cu
#define SPI_CLEAR_FLAGS (SPI_IFCR_EOTC | SPI_IFCR_TXTFC | SPI_IFCR_OVRC | SPI_IFCR_MODFC | SPI_IFCR_SUSPC)

static void write_protect(int enabled)
{
    GPIOE->BSRR = enabled ? (1u << 16) : 1u;  /* PE0 WP#, active low. */
    __DSB();
}

static int initialized;

static void chip_select(int selected)
{
    GPIOH->BSRR = selected ? 0x00200000u : 0x00000020u;
}

void openfgbl_nor_stop(void)
{
    if (!initialized) return;
    chip_select(0);
    write_protect(1);
    RCC->APB2ENR &= ~RCC_APB2ENR_SPI5EN;
    (void)RCC->APB2ENR;
    initialized = 0;
}

static void gpio_mask(volatile uint32_t *reg, uint32_t mask, uint32_t value)
{
    *reg = (*reg & ~mask) | value;
}

static int init(void)
{
    if (initialized) return 1;
    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOEEN | RCC_AHB4ENR_GPIOFEN | RCC_AHB4ENR_GPIOHEN;
    (void)RCC->AHB4ENR;

    write_protect(1);
    gpio_mask(&GPIOE->OTYPER, 1u, 0);
    gpio_mask(&GPIOE->PUPDR, 3u, 0);
    gpio_mask(&GPIOE->MODER, 3u, 1u);

    gpio_mask(&GPIOF->MODER, 0x000c0000u, 0x00080000u);  /* PF9 MOSI AF5. */
    gpio_mask(&GPIOF->OTYPER, 0x00000200u, 0);
    gpio_mask(&GPIOF->OSPEEDR, 0x000c0000u, 0x00040000u);
    gpio_mask(&GPIOF->PUPDR, 0x000c0000u, 0x00080000u);
    gpio_mask(&GPIOF->AFR[1], 0x000000f0u, 0x00000050u);

    gpio_mask(&GPIOH->MODER, 0x0000f000u, 0x0000a000u);  /* PH6/7 SCK/MISO AF5. */
    gpio_mask(&GPIOH->OTYPER, 0x000000c0u, 0);
    gpio_mask(&GPIOH->OSPEEDR, 0x0000f000u, 0x00005000u);
    gpio_mask(&GPIOH->PUPDR, 0x0000f000u, 0x0000a000u);
    gpio_mask(&GPIOH->AFR[0], 0xff000000u, 0x55000000u);

    chip_select(0);
    gpio_mask(&GPIOH->MODER, 0x00000c00u, 0x00000400u);  /* PH5 CS. */
    gpio_mask(&GPIOH->OTYPER, 0x00000020u, 0);
    gpio_mask(&GPIOH->OSPEEDR, 0x00000c00u, 0x00000c00u);
    gpio_mask(&GPIOH->PUPDR, 0x00000c00u, 0);
    if (!openfgbl_spi_clock_start()) return 0;
    RCC->APB2ENR |= RCC_APB2ENR_SPI5EN;
    (void)RCC->APB2ENR;
    SPI5->CR1 = 0;
    SPI5->IFCR = SPI_CLEAR_FLAGS;
    SPI5->CR1 = SPI_CR1_SSI;
    /* ES0392 2.22.5: keep CRCSIZE at eight bits even with CRC disabled. */
    SPI5->CFG1 = SPI_CFG1_MBR_0 | (7u << SPI_CFG1_CRCSIZE_Pos) | 7u;
    SPI5->CFG2 = SPI_CFG2_MASTER | SPI_CFG2_SSM;
    SPI5->CR2 = 0;
    initialized = 1;
    return 1;
}

static void begin_transfer(uint16_t length)
{
    chip_select(1);
    SPI5->CR1 = SPI_CR1_SSI;
    SPI5->IFCR = SPI_CLEAR_FLAGS;
    SPI5->CR2 = length;
    SPI5->CR1 = SPI_CR1_SSI | SPI_CR1_SPE;
}

static bool spi_wait(uint32_t flag)
{
    uint32_t status = SPI5->SR;
    if (!(status & (flag | SPI_SR_OVR))) {
        if (!openfgbl_wait_flag(&SPI5->SR, flag | SPI_SR_OVR)) return false;
        status = SPI5->SR;
    }
    return !(status & SPI_SR_OVR);
}

static int end_transfer(int ok)
{
    /* ES0392 2.22.6: leave time for the last SCK edge after EOT.
     * Two APB reads take at least one SCK period on both clock profiles. */
    (void)SPI5->SR;
    (void)SPI5->SR;
    SPI5->CR1 = SPI_CR1_SSI;
    SPI5->IFCR = SPI_CLEAR_FLAGS;
    chip_select(0);
    return ok;
}

static int transfer(const uint8_t *tx, uint8_t *rx, uint16_t length)
{
    if (!init()) return 0;
    begin_transfer(length);
    for (uint16_t i = 0; i < length; i++) {
        if (!spi_wait(SPI_SR_TXP)) return end_transfer(0);
        *(volatile uint8_t *)&SPI5->TXDR = tx[i];
        if (i == 0) SPI5->CR1 = SPI_CR1_SSI | SPI_CR1_SPE | SPI_CR1_CSTART;
        if (!spi_wait(SPI_SR_RXP)) return end_transfer(0);
        uint8_t value = *(volatile uint8_t *)&SPI5->RXDR;
        if (rx != 0) rx[i] = value;
    }
    return end_transfer(spi_wait(SPI_SR_EOT));
}

static int read_status(uint8_t *status)
{
    uint8_t tx[2] = {0x05u, 0};
    uint8_t rx[2];
    if (!transfer(tx, rx, sizeof(tx))) return 0;
    *status = rx[1];
    return 1;
}

static int write_enable(void)
{
    const uint8_t command = 0x06u;
    uint8_t status;
    return transfer(&command, 0, 1) && read_status(&status) &&
           (status & (NOR_WEL | NOR_BP | NOR_BUSY)) == NOR_WEL;
}

static int wait_ready(void)
{
    uint32_t start = openfgbl_millis(), last = start;
    uint8_t status;
    for (;;) {
        uint32_t now = openfgbl_millis();
        if (now - start >= 60000u || !read_status(&status)) return 0;
        if ((status & NOR_BUSY) == 0) return 1;
        if (now != last) {
            openfgbl_watchdog_refresh();
            openfgbl_service_supply_poll();
        }
        last = now;
    }
}

int openfgbl_nor_identify(uint8_t jedec[3])
{
    const uint8_t tx[] = {0x9fu, 0, 0, 0};
    uint8_t rx[sizeof(tx)], status;
    if (!read_status(&status) || (status & NOR_BUSY) || !transfer(tx, rx, sizeof(tx))) return 0;
    if (rx[1] && rx[1] != 0xffu) {
        for (unsigned i = 0; i < 3; i++) jedec[i] = rx[i + 1];
    }
    return 1;
}

/* Inline so the read and program loops each have a fixed direction. */
__STATIC_FORCEINLINE int addressed_transfer(uint8_t opcode, uint32_t offset,
                                           const uint8_t *tx, uint8_t *rx, unsigned length)
{
    const bool reading = rx != 0;
    if (length && !tx && !rx) return 0;
    begin_transfer(length + 4u);
    if (!spi_wait(SPI_SR_TXP)) return end_transfer(0);
    SPI5->TXDR = __REV(((uint32_t)opcode << 24) | (offset & 0x00ffffffu));
    SPI5->CR1 = SPI_CR1_SSI | SPI_CR1_SPE | SPI_CR1_CSTART;

    /* SPI5 packs four 8-bit frames per word. Queue at most two words,
     * including the command, so even a full stop cannot overflow RX.
     * Each received word frees space for the next transmit word. */
    if (length >= 4) SPI5->TXDR = reading ? 0 : __UNALIGNED_UINT32_READ(tx);
    if (!spi_wait(SPI_SR_RXWNE)) return end_transfer(0);
    (void)SPI5->RXDR;
    while (length >= 4) {
        if (length >= 8) SPI5->TXDR = reading ? 0 : __UNALIGNED_UINT32_READ(tx + 4);
        if (!spi_wait(SPI_SR_RXWNE)) return end_transfer(0);
        uint32_t word = SPI5->RXDR;
        if (reading) {
            __UNALIGNED_UINT32_WRITE(rx, word);
            rx += 4;
        } else {
            tx += 4;
        }
        length -= 4;
    }

    /* TSIZE counts bytes. Send exactly the remaining clocks and drain
     * the final partial word only after the last byte has arrived. */
    for (unsigned i = 0; i < length; i++) {
        *(volatile uint8_t *)&SPI5->TXDR = reading ? 0 : tx[i];
    }
    if (!spi_wait(SPI_SR_EOT)) return end_transfer(0);
    for (unsigned i = 0; i < length; i++) {
        uint8_t value = *(volatile uint8_t *)&SPI5->RXDR;
        if (reading) rx[i] = value;
    }
    return end_transfer(1);
}

int openfgbl_nor_read(uint32_t offset, uint8_t *destination, uint16_t length, bool wait)
{
    uint8_t status;
    if (wait ? !wait_ready() : (!read_status(&status) || (status & NOR_BUSY))) return 0;
    while (length != 0) {
        uint16_t chunk = length > UINT16_MAX - 4u ? UINT16_MAX - 4u : length;
        if (!addressed_transfer(0x03u, offset, 0, destination, chunk)) return 0;
        offset += chunk;
        destination += chunk;
        length -= chunk;
    }
    return 1;
}

static int modify(uint8_t opcode, uint32_t offset, const uint8_t *source, uint16_t length)
{
    uint8_t status;
    /* Respect existing block protection. SRWD and BP are nonvolatile. */
    if (!wait_ready() || !read_status(&status) || (status & NOR_BP)) return 0;
    write_protect(0);
    int ok = write_enable() && addressed_transfer(opcode, offset, source, 0, length) &&
             wait_ready() && read_status(&status) && !(status & (NOR_BUSY | NOR_WEL | NOR_BP));
    write_protect(1);
    return ok;
}

int openfgbl_nor_erase(uint32_t offset, uint32_t length)
{
    return modify(length == 4096u ? 0x20u : 0xd8u, offset, 0, 0);
}

int openfgbl_nor_write(uint32_t offset, const uint8_t *source, uint16_t length)
{
    if (!source || !length || length > PAGE_SIZE - offset % PAGE_SIZE) return 0;
    return modify(0x02u, offset, source, length);
}
