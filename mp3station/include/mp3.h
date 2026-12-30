// #######################################################################
// ###                                                                 ###
// ###                    STA013 (MP3 Decoder)                         ###
// ###                                                                 ###
// ### Control via bit-bang I2C, data via SPI while DATA_REQ is high.  ###
// ###                                                                 ###
// #######################################################################
#ifndef MP3_H
#define MP3_H 1

#include <stdint.h>

/************************************************************************/
/* Definitions                                                          */
/************************************************************************/
#define MP3_STA_IDENT_VALUE     0xAC        // register IDENT always reads 0xAC

/************************************************************************/
/* Public                                                               */
/************************************************************************/

/**
 * Initializes module: hardware reset, IDENT check, configuration table.
 *
 * @return The value read from register IDENT (0xAC = STA013 present).
 */
uint8_t mp3_init();

/**
 * Starts decoding (RUN + PLAY) and enables the serial data input.
 *
 * @param vol (I) Output attenuation (1 dB per step, 0 = loudest).
 */
void mp3_start(uint8_t vol);

/**
 * Stops decoding (RUN + PLAY off) and disables the serial data input.
 */
void mp3_stop();

/**
 * Sets PLAY (pause/resume, the decoder keeps its buffer).
 *
 * @param enable (I) The PLAY flag.
 */
void mp3_set_play(bool enable);

/**
 * Sets the volume (registers DLA and DRA).
 *
 * @param vol (I) Output attenuation (1 dB per step, 0 = loudest).
 */
void mp3_set_volume(uint8_t vol);

/**
 * Reads register ERROR_CODE.
 *
 * @return The error code (0 = no error since reset).
 */
uint8_t mp3_error_code();

/**
 * Feeds bytes via SPI as long as DATA_REQ is high.
 *
 * Feeds at most MP3_FEED_MAX bytes per call so that the caller's loop
 * keeps running.
 *
 * @param data (I) The bytes to feed.
 * @param len (I) The number of bytes available.
 * @return The number of bytes fed (0 if the STA013 wants no data).
 */
uint8_t mp3_feed(const uint8_t* data, uint8_t len);

#endif // MP3_H
