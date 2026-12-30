// #######################################################################
// ###                                                                 ###
// ###                    SPI Protocol                                 ###
// ###                                                                 ###
// #######################################################################
#include "spi.h"

#include "pindef.h"

#include <avr/io.h>

/************************************************************************/
/* Public                                                               */
/************************************************************************/

// Initializes Module.
void spi_init() {
	// prepare pins
	PORTB&=~(PINB_MOSI|PINB_SCK);
	PORTB|=(PINB_MISO|PINB_CSA);
	DDRB&=~PINB_MISO;
	DDRB|=PINB_MOSI|PINB_SCK|PINB_CSA;
	
	// configure SPI
	// SPIE (SPI interrupt enable)
	// SPE (SPI enable)
	// DORD (Data order)		    -> 0: MSB of the data word is transmitted first / 1: LSB of the data word is transmitted first.
	// MSTR (Master/slave select)	-> 0: Slave / 1: Master
	// CPOL (Clock polarity)		-> 0: Leading edge = Rising + Trailing edge = Falling (SCK low when idle) / 1: Leading edge = Falling + Trailing edge = Rising
	// CPHA (Clock phase)			-> 0: Leading edge = Sample + Trailing edge = Setup / 1: Leading edge = Setup + Trailing edge = Sample
	// SPRx (SPI clock rate select)	-> 000: fosc/4, 001: fosc/16, 010: fosc/64, 011: fosc/128, 100: fosc/2, 101: fosc/8, 110: fosc/32, 111: fosc/64
	SPCR=(0<<SPIE)|(1<<SPE)|(0<<DORD)|(1<<MSTR)|(0<<CPOL)|(0<<CPHA)|(0<<SPR0)|(0<<SPR1);
	SPSR|=(1<<SPI2X);
}

// Write/Read to/from SPI.
uint8_t spi_write(uint8_t val) {
	SPDR=val;
	while (!(SPSR&(1<<SPIF)));	
	return SPDR;	
}

// Sets chip-select.
void spi_select(bool select) {
	if (select) {
		PORTB|=PINB_CSA;		
	} else {
		PORTB&=~PINB_CSA;
	}
}
