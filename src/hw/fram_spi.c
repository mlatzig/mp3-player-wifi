#include "mp3pw/fram_spi.h"

#include "hardware/gpio.h"
#include "hardware/spi.h"

#define FRAM_SPI    spi0
#define FRAM_CS_PIN 27

#define FRAM_WREN  0x06u
#define FRAM_RDSR  0x05u
#define FRAM_READ  0x03u
#define FRAM_WRITE 0x02u
#define FRAM_RDID  0x9Fu

static void cs(int level)
{
    gpio_put(FRAM_CS_PIN, level);
}

void fram_spi_rdid(uint8_t id[9])
{
    uint8_t cmd = FRAM_RDID;
    cs(0);
    spi_write_blocking(FRAM_SPI, &cmd, 1);
    spi_read_blocking(FRAM_SPI, 0x00, id, 9);
    cs(1);
}

uint8_t fram_spi_rdsr(void)
{
    uint8_t cmd = FRAM_RDSR, sr = 0;
    cs(0);
    spi_write_blocking(FRAM_SPI, &cmd, 1);
    spi_read_blocking(FRAM_SPI, 0x00, &sr, 1);
    cs(1);
    return sr;
}

bool fram_spi_present(void)
{
    uint8_t id[9];
    fram_spi_rdid(id);
    for (int i = 0; i < 6; i++)
        if (id[i] != 0x7F)
            return false;
    return id[6] == 0xC2;
}

static bool in_range(uint32_t addr, uint32_t len)
{
    return addr <= FRAM_SIZE && len <= FRAM_SIZE - addr;
}

int fram_spi_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    if (!in_range(addr, len))
        return -1;
    uint8_t hdr[3] = {FRAM_READ, (uint8_t)(addr >> 8), (uint8_t)addr};
    cs(0);
    spi_write_blocking(FRAM_SPI, hdr, 3);
    if (len)
        spi_read_blocking(FRAM_SPI, 0x00, buf, len);
    cs(1);
    return 0;
}

int fram_spi_write(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    if (!in_range(addr, len))
        return -1;
    uint8_t wren = FRAM_WREN;
    cs(0);
    spi_write_blocking(FRAM_SPI, &wren, 1);
    cs(1);
    uint8_t hdr[3] = {FRAM_WRITE, (uint8_t)(addr >> 8), (uint8_t)addr};
    cs(0);
    spi_write_blocking(FRAM_SPI, hdr, 3);
    if (len)
        spi_write_blocking(FRAM_SPI, buf, len);
    cs(1);
    return 0;
}

static int mem_read(void *ctx, uint32_t addr, uint8_t *buf, uint32_t len)
{
    (void)ctx;
    return fram_spi_read(addr, buf, len);
}

static int mem_write(void *ctx, uint32_t addr, const uint8_t *buf, uint32_t len)
{
    (void)ctx;
    return fram_spi_write(addr, buf, len);
}

void fram_spi_mem(ps_mem_t *mem)
{
    mem->read = mem_read;
    mem->write = mem_write;
    mem->ctx = 0;
}
