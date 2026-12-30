// #######################################################################
// ###                                                                 ###
// ###                     MP3 Player                                  ###
// ###                                                                 ###
// ### ATmega328P (14.7456 MHz external Crystal) + STA013              ###
// ### (see pindef.h for pinouts)                                      ###
// ### -U lfuse:w:0xff:m -U hfuse:w:0xd1:m -U efuse:w:0xff:m           ###
// ###                                                                 ###
// ### Plays an MP3 stream received over the UART, protocol see        ###
// ### docs/stream-protocol.md.                                        ###
// ###                                                                 ###
// #######################################################################
#include <stdint.h>
#include <avr/io.h>
#include <avr/interrupt.h>

#include "pindef.h"
#include "core.h"
#include "i2c.h"
#include "spi.h"
#include "mp3.h"
#include "stream.h"

/************************************************************************/
/* Prototypes                                                           */
/************************************************************************/

/**
 * Main entry point.
 */
int main();

/**
 * Inits all.
 */
static void _main_init();

/************************************************************************/
/* Public                                                               */
/************************************************************************/

// Main entry point.
int main() {
    _main_init();
    while (true) {
        stream_poll();
    }
}

/************************************************************************/
/* Private                                                              */
/************************************************************************/

// Inits all.
static void _main_init() {
    cli();
    core_init();
    i2c_init();
    spi_init();
    uint8_t ident=mp3_init();
    stream_init(ident);
    sei();
    stream_hello();
}
