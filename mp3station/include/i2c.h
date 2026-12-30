// #######################################################################
// ###                                                                 ###
// ###                    I2C Protocol                                 ###
// ###                                                                 ###
// #######################################################################
#ifndef I2C_H
#define I2C_H 1

#include "pindef.h"

#include <util/delay.h>

/************************************************************************/
/* Definitions                                                          */
/************************************************************************/

// ### DELAY
#ifndef I2C_DELAY
# define I2C_DELAY			_delay_us(5);  // I2C Clock = 200kHz
#endif // I2C_DELAY

/************************************************************************/
/* Public                                                               */
/************************************************************************/

/** 
 * Initialize Module.
 */
void i2c_init();

/** 
 * Perform START condition.
 */
void i2c_start();

/** 
 * Perform STOP condition.
 */
void i2c_stop();

/** 
 * Send Byte & Get ACK.
 * 
 * @param b (I) The byte to send.
 * @return The ACK flag.
 */
bool i2c_send(uint8_t b);

/** 
 * Receive Byte & Set ACK.
 * 
 * @param ack (I) The ACK flag.
 * @return The byte received.
 */
uint8_t i2c_recv(bool ack);

#endif // I2C_H
