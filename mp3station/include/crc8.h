// #######################################################################
// ###                                                                 ###
// ###        CRC-8 (Dallas/Maxim, same table as LibCrc8)              ###
// ###                                                                 ###
// #######################################################################
#ifndef CRC8_H
#define CRC8_H 1

#include <stdint.h>
#include <avr/pgmspace.h>

/************************************************************************/
/* Data                                                                 */
/************************************************************************/
extern const uint8_t CRC8_TABLE[] PROGMEM;

/************************************************************************/
/* Public                                                               */
/************************************************************************/

/**
 * Adds one byte to a running CRC (inline, also used by the RX ISR).
 *
 * @param crc (I) The CRC so far (0 at the start).
 * @param b (I) The byte.
 * @return The new CRC.
 */
static inline uint8_t crc8_step(uint8_t crc, uint8_t b) {
    return pgm_read_byte(&CRC8_TABLE[crc^b]);
}

/**
 * Continues a CRC over a buffer.
 *
 * @param data (I) The pointer to data.
 * @param num (I) The number of bytes.
 * @param crc (I) The CRC so far (0 at the start).
 * @return The new CRC.
 */
uint8_t crc8_calc(const uint8_t* data, uint8_t num, uint8_t crc);

#endif // CRC8_H
