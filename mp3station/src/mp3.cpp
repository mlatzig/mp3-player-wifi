// #######################################################################
// ###                                                                 ###
// ###                    STA013 (MP3 Decoder)                         ###
// ###                                                                 ###
// ### Control via bit-bang I2C, data via SPI while DATA_REQ is high.  ###
// ###                                                                 ###
// #######################################################################
#include "mp3.h"
#include "pindef.h"
#include "i2c.h"
#include "spi.h"
#include "sta013_config.h"

#include <stdint.h>
#include <avr/io.h>
#include <avr/pgmspace.h>
#include <util/delay.h>

/************************************************************************/
/* Definitions                                                          */
/************************************************************************/

// === STA013 ===
#define MP3_STA_RESET_DELAY     10          // delay for HW reset in ms
#define MP3_FEED_MAX            32          // max. bytes per mp3_feed() call

// i2c
#define MP3_STA_DEV             0x86
#define MP3_STA_DEV_WRITE       (MP3_STA_DEV)
#define MP3_STA_DEV_READ        (MP3_STA_DEV|1)

// registers
#define MP3_STA_REG_VERSION     0x00        // RO: Identify the IC.
#define MP3_STA_REG_IDENT       0x01        // RO: Returns always 0xAC.
#define MP3_STA_REG_ERROR_CODE  0x0F        // Error: (0x00 = No error since the last SW or HW Reset, 0x01 = CRC Failure, 0x02 = DATA not available)
#define MP3_STA_REG_SOFT_RESET  0x10        // Soft Reset
#define MP3_STA_REG_PLAY        0x13        // Play (0 = normal operation; 1 = play)
#define MP3_STA_REG_RUN         0x72        // Run (0 = idle mode; 1 = run)
#define MP3_STA_REG_DLA         0x46        // Left -> left output attenuation (1 dB per step)
#define MP3_STA_REG_DRA         0x48        // Right -> right output attenuation (1 dB per step)

/************************************************************************/
/* Prototypes                                                           */
/************************************************************************/

/**
 * Sets register.
 *
 * @param reg (I) The register (see MP3_STA_REG_xxx).
 * @param val (I) The value.
 */
static void _mp3_sta_set(uint8_t reg, uint8_t val);

/**
 * Gets register.
 *
 * @param reg (I) The register (see MP3_STA_REG_xxx).
 * @return The value.
 */
static uint8_t _mp3_sta_get(uint8_t reg);

/************************************************************************/
/* Public                                                               */
/************************************************************************/

// Initializes module: hardware reset, IDENT check, configuration table.
uint8_t mp3_init() {
    // prepare pins
    PORTD|=PIND_XRST;
    DDRD|=PIND_XRST;
    PORTD&=~PIND_XDREQ;
    DDRD&=~PIND_XDREQ;
    spi_select(false);                      // serial input disabled until mp3_start()

    // hardware reset of STA013
    PORTD&=~PIND_XRST;
    _delay_ms(MP3_STA_RESET_DELAY);
    PORTD|=PIND_XRST;
    _delay_ms(MP3_STA_RESET_DELAY);

    // check register IDENT (must be 0xAC)
    uint8_t ident=_mp3_sta_get(MP3_STA_REG_IDENT);
    if (MP3_STA_IDENT_VALUE!=ident) {
        return ident;
    }

    // configure registers (firmware/patch)
    uint16_t i=0;
    uint8_t reg=0;
    do {
        reg=pgm_read_byte(&STA013_INIT[i++]);
        if (reg) {
            _mp3_sta_set(reg,pgm_read_byte(&STA013_INIT[i++]));
            if (MP3_STA_REG_SOFT_RESET==reg) {
                _delay_ms(10);
            }
        }
    } while (reg);
    return ident;
}

// Starts decoding (RUN + PLAY) and enables the serial data input.
void mp3_start(uint8_t vol) {
    _mp3_sta_set(MP3_STA_REG_RUN,1);
    _mp3_sta_set(MP3_STA_REG_PLAY,1);
    mp3_set_volume(vol);
    spi_select(true);
}

// Stops decoding (RUN + PLAY off) and disables the serial data input.
void mp3_stop() {
    spi_select(false);
    _mp3_sta_set(MP3_STA_REG_RUN,0);
    _mp3_sta_set(MP3_STA_REG_PLAY,0);
}

// Sets PLAY (pause/resume, the decoder keeps its buffer).
void mp3_set_play(bool enable) {
    _mp3_sta_set(MP3_STA_REG_PLAY,enable ? 1 : 0);
}

// Sets the volume (registers DLA and DRA).
void mp3_set_volume(uint8_t vol) {
    // DLA/DRA are the direct channels; DLB/DRB (cross mix) stay at 0xFF = off
    _mp3_sta_set(MP3_STA_REG_DLA,vol);
    _mp3_sta_set(MP3_STA_REG_DRA,vol);
}

// Reads register ERROR_CODE.
uint8_t mp3_error_code() {
    return _mp3_sta_get(MP3_STA_REG_ERROR_CODE);
}

// Feeds bytes via SPI as long as DATA_REQ is high.
uint8_t mp3_feed(const uint8_t* data, uint8_t len) {
    if (len>MP3_FEED_MAX) {
        len=MP3_FEED_MAX;
    }
    uint8_t n=0;
    while ((n<len)&&(PIND&PIND_XDREQ)) {
        SPDR=data[n++];
        while (!(SPSR&(1<<SPIF)));
    }
    return n;
}

/************************************************************************/
/* Private                                                              */
/************************************************************************/

// Sets register.
static void _mp3_sta_set(uint8_t reg, uint8_t val) {
    i2c_start();
    i2c_send(MP3_STA_DEV_WRITE);
    i2c_send(reg);
    i2c_send(val);
    i2c_stop();
}

// Gets register.
static uint8_t _mp3_sta_get(uint8_t reg) {
    i2c_start();
    i2c_send(MP3_STA_DEV_WRITE);
    i2c_send(reg);
    i2c_start();
    i2c_send(MP3_STA_DEV_READ);
    uint8_t val=i2c_recv(true);             // true = release SDA = NACK (last byte)
    i2c_stop();
    return val;
}
