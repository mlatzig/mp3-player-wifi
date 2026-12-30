// #######################################################################
// ###                                                                 ###
// ###                    SPI Protocol                                 ###
// ###                                                                 ###
// #######################################################################
#ifndef SPI_H
#define SPI_H 1

#include <stdint.h>

/************************************************************************/
/* Public                                                               */
/************************************************************************/

/** 
 * Initialize Module.
 */
void spi_init();

/** 
 * Write/Read to/from SPI.
 * 
 * @param val (I) The byte to send.
 * @return The byte read.
 */
uint8_t spi_write(uint8_t val);

/** 
 * Sets chip-select.
 * 
 * @param select (I) The flag.
 */
void spi_select(bool select);


#endif // SPI_H
