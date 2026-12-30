#ifndef MP3PW_NAND_SPI_H
#define MP3PW_NAND_SPI_H

#include <stdint.h>

#include "mp3pw/w25n.h"

/* SPI0 (SCK GP18, MOSI GP19, MISO GP20) to the W25N02KV NAND; CS1 GP26 (U$2), CS2 GP27 (U$1, idle high) */

/* SPI clock for normal operation (the bench in key b measures 20.8 / 31.25 / 62.5 MHz) */
#define NAND_SPI_HZ 31250000u

/* Sets up SPI0 and both CS lines (high); returns the actual SPI clock in Hz */
uint32_t nand_spi_init(uint32_t hz);

/* Changes the SPI clock; returns the actual clock in Hz */
uint32_t nand_spi_set_hz(uint32_t hz);

/* Fills spi with the transport over SPI0 and CS1 (GP26): now_us = time_us_32, poll = NULL */
void nand_spi_transport(w25n_spi_t *spi);

#endif
