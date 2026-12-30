// #######################################################################
// ###                                                                 ###
// ###                    I2C Protocol                                 ###
// ###                                                                 ###
// #######################################################################
#include "i2c.h"

#include <avr/io.h>

/************************************************************************/
/* Public                                                               */
/************************************************************************/

// Initializes Module.
void i2c_init() {
	// Prepare Pins
	PORTB&=~(PINB_SCL|PINB_SDA);
	
	// Set SDA as output by default
	DDRB|=(PINB_SCL|PINB_SDA);
}

// Shutdown Module.
void i2c_shutdown() {
	PORTB&=~(PINB_SCL|PINB_SDA);
	DDRB&=~(PINB_SCL|PINB_SDA);
}

// Performs START Condition.
void i2c_start() {
	// While SCL=HIGH, SDA=HIGH-LOW-transition
	DDRB&=~PINB_SDA;
	DDRB&=~PINB_SCL;
	I2C_DELAY
	DDRB|=PINB_SDA;				
	I2C_DELAY
	DDRB|=PINB_SCL;
	I2C_DELAY
}

// Performs STOP Condition.
void i2c_stop() {
	// While SCL=HIGH, SDA=LOW-HIGH-transition
	DDRB|=PINB_SDA;
	DDRB&=~PINB_SCL;
	I2C_DELAY
	DDRB&=~PINB_SDA;
	I2C_DELAY
	DDRB|=PINB_SCL;
	I2C_DELAY
}

// Send Byte & Get ACK.
bool i2c_send(uint8_t b) {
	// Send Byte
	for (uint8_t i=0;i<8;i++) {
		if (b&0x80) {
			DDRB&=~PINB_SDA;
		} else {
			DDRB|=PINB_SDA;
		}
		b<<=1;
		DDRB&=~PINB_SCL;
		I2C_DELAY
		DDRB|=PINB_SCL;
		I2C_DELAY
	}
	
	// Wait for ACK
	DDRB&=~PINB_SDA;
	DDRB&=~PINB_SCL;
	I2C_DELAY
	bool ack = PINB & PINB_SDA;
	DDRB|=PINB_SCL;
	DDRB|=PINB_SDA;
	I2C_DELAY
	return ack;
}

// Receive Byte & Set ACK.
uint8_t i2c_recv(bool ack) {
	// Read Byte
	uint8_t b=0;
	DDRB&=~PINB_SDA;
	for (uint8_t i=0;i<8;i++) {
		DDRB&=~PINB_SCL;
		I2C_DELAY
		b<<=1;
		if (PINB&PINB_SDA) {
			b|=1;
		}		
		DDRB|=PINB_SCL;
		I2C_DELAY
	}

	// Send ACK
	if (ack) {
		DDRB&=~PINB_SDA;
	} else {
		DDRB|=PINB_SDA;
	}
	DDRB&=~PINB_SCL;
	I2C_DELAY
	DDRB|=PINB_SCL;
	I2C_DELAY				
	
	// Reset SDA
	DDRB&=~PINB_SDA;
	return b;
}
