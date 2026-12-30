#include "mp3pw/oled.h"

#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"

#define OLED_SPI spi1
#define PIN_SCK 10
#define PIN_MOSI 11
#define PIN_CS 12
#define PIN_DC 14
#define PIN_RES 15
#define OLED_BAUD (8u * 1000u * 1000u)   /* SSD1309: serial clock cycle >= 100 ns */

static void send(bool data, const uint8_t *p, size_t n)
{
    gpio_put(PIN_DC, data);
    gpio_put(PIN_CS, 0);
    spi_write_blocking(OLED_SPI, p, n);
    gpio_put(PIN_CS, 1);
}

void oled_start(void)
{
    spi_init(OLED_SPI, OLED_BAUD);
    spi_set_format(OLED_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MOSI, GPIO_FUNC_SPI);
    gpio_init(PIN_CS);
    gpio_set_dir(PIN_CS, GPIO_OUT);
    gpio_put(PIN_CS, 1);
    gpio_init(PIN_DC);
    gpio_set_dir(PIN_DC, GPIO_OUT);
    gpio_init(PIN_RES);
    gpio_set_dir(PIN_RES, GPIO_OUT);
    gpio_put(PIN_RES, 0);   /* datasheet: RES# low >= 3 us after VDD is stable */
    sleep_ms(1);
    gpio_put(PIN_RES, 1);
    sleep_ms(1);
    static const uint8_t init[] = {
        0xAE,         /* display off */
        0xD5, 0xA0,   /* clock divide / oscillator */
        0xA8, 0x3F,   /* multiplex 64 */
        0xD3, 0x00,   /* display offset 0 */
        0x40,         /* start line 0 */
        0xA1,         /* segment remap (column 127 = SEG0) */
        0xC8,         /* COM scan from COM63 */
        0xDA, 0x12,   /* COM pins: alternative */
        0x81, 0x7F,   /* contrast */
        0xD9, 0x22,   /* pre-charge */
        0xDB, 0x34,   /* VCOMH */
        0xA4,         /* show RAM */
        0xA6,         /* normal (not inverted) */
        0x20, 0x00,   /* horizontal addressing */
    };
    send(false, init, sizeof init);
}

void oled_power(bool on)
{
    uint8_t c = on ? 0xAF : 0xAE;
    send(false, &c, 1);
}

void oled_frame(const uint8_t fb[1024])
{
    static const uint8_t window[] = {0x21, 0, 127, 0x22, 0, 7};   /* columns 0-127, pages 0-7 */
    send(false, window, sizeof window);
    send(true, fb, 1024);
}
