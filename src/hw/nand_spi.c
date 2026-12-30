#include "mp3pw/nand_spi.h"

#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pico/time.h"

#define NAND_SPI      spi0
#define NAND_SCK_PIN  18
#define NAND_MOSI_PIN 19
#define NAND_MISO_PIN 20
#define NAND_CS1_PIN  26
#define NAND_CS2_PIN  27

static void cs_init(uint pin)
{
    gpio_init(pin);
    gpio_put(pin, 1);
    gpio_set_dir(pin, GPIO_OUT);
}

uint32_t nand_spi_init(uint32_t hz)
{
    cs_init(NAND_CS1_PIN);
    cs_init(NAND_CS2_PIN);
    uint32_t actual = spi_init(NAND_SPI, hz);
    spi_set_format(NAND_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(NAND_SCK_PIN, GPIO_FUNC_SPI);
    gpio_set_function(NAND_MOSI_PIN, GPIO_FUNC_SPI);
    gpio_set_function(NAND_MISO_PIN, GPIO_FUNC_SPI);
    return actual;
}

uint32_t nand_spi_set_hz(uint32_t hz)
{
    return spi_set_baudrate(NAND_SPI, hz);
}

static void xfer(void *ctx, const uint8_t *hdr, size_t hdr_len, const uint8_t *tx, size_t tx_len, uint8_t *rx,
                 size_t rx_len)
{
    (void)ctx;
    gpio_put(NAND_CS1_PIN, 0);
    spi_write_blocking(NAND_SPI, hdr, hdr_len);
    if (tx_len)
        spi_write_blocking(NAND_SPI, tx, tx_len);
    if (rx_len)
        spi_read_blocking(NAND_SPI, 0x00, rx, rx_len);
    gpio_put(NAND_CS1_PIN, 1);
}

static uint32_t now_us(void *ctx)
{
    (void)ctx;
    return time_us_32();
}

void nand_spi_transport(w25n_spi_t *spi)
{
    spi->xfer = xfer;
    spi->now_us = now_us;
    spi->poll = NULL;
    spi->ctx = NULL;
}
