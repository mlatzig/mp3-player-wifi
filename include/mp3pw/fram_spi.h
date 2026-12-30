#ifndef MP3PW_FRAM_SPI_H
#define MP3PW_FRAM_SPI_H

#include <stdbool.h>
#include <stdint.h>

#include "mp3pw/posstore.h"

/* FM25V01 SPI FRAM (16 KB) on SPI0 (shared with the NAND), CS GP27. Call after nand_spi_init; main loop only. */

#define FRAM_SIZE 16384u

/* 9Fh: six 7Fh continuation bytes, then C2h (manufacturer), two product bytes */
void fram_spi_rdid(uint8_t id[9]);
uint8_t fram_spi_rdsr(void);
bool fram_spi_present(void); /* id[6] == 0xC2 after six 0x7F */
int fram_spi_read(uint32_t addr, uint8_t *buf, uint32_t len);        /* 0 ok, -1 range */
int fram_spi_write(uint32_t addr, const uint8_t *buf, uint32_t len); /* WREN + WRITE; 0 ok, -1 range */
void fram_spi_mem(ps_mem_t *mem);                                    /* posstore backend */

#endif
