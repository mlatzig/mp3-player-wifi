// #######################################################################
// ###                                                                 ###
// ###                    Pin Definitions                              ###
// ###                                                                 ###
// #######################################################################
#ifndef PINDEF_H
#define PINDEF_H 1

#include <avr/interrupt.h>

/************************************************************************/
/* Definitions                                                          */
/************************************************************************/

// ### PINS
#define PINB_SCL            (1<<0)			// PB0: SCL   (I2C/STA013: Clock)
#define PINB_SDA            (1<<1)			// PB1: SDA   (I2C/STA013: Data)
#define PINB_CSA            (1<<2)          // PB2: CSA   (SPI/STA013: Chip Select)
#define PINB_MOSI           (1<<3)          // PB3: MOSI  (SPI: Master Out / Slave In)
#define PINB_MISO           (1<<4)          // PB4: MISO  (SPI: Master In / Slave Out)
#define PINB_SCK            (1<<5)          // PB5: SCK   (SPI: Serial Clock)

#define PIND_RXD            (1<<0)			// PD0: RXD   (UART: Serial In)
#define PIND_TXD            (1<<1)			// PD1: TXD   (UART: Serial Out)
#define PIND_XRST           (1<<3)          // PD3: XRST  (STA013: Reset)
#define PIND_XDREQ          (1<<4)          // PD3: XDREQ (STA013: Data Request)

#endif // PINDEF_H
