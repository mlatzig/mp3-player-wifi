// #######################################################################
// ###                                                                 ###
// ###              Serial Stream Protocol (device side)               ###
// ###                                                                 ###
// ### Contract: docs/stream-protocol.md (v1)                          ###
// ### Frame: A5 TYPE ARG LEN PAYLOAD[LEN] CRC8(TYPE..PAYLOAD)         ###
// ###                                                                 ###
// #######################################################################
#ifndef STREAM_H
#define STREAM_H 1

#include <stdint.h>

/************************************************************************/
/* Definitions                                                          */
/************************************************************************/
#define STREAM_PROTO_VERSION    1           // PROTO_VERSION of the contract
#define STREAM_CHUNK_SIZE       128         // N: bytes per chunk (<= 255)
#define STREAM_WINDOW           8           // W: slots (power of two, 2..64)

/************************************************************************/
/* Public                                                               */
/************************************************************************/

/**
 * Initializes module: UART, timebase (Timer1), slots.
 *
 * Must be called with interrupts disabled; sends nothing yet.
 *
 * @param ident (I) The STA013 IDENT value from mp3_init() (0xAC = ok).
 */
void stream_init(uint8_t ident);

/**
 * Sends the hello frame H (and a T line with the STA013 state).
 *
 * Call once after interrupts have been enabled.
 */
void stream_hello();

/**
 * Does the stream work: commands, requests, retries, feeding the STA013.
 *
 * Call from the main loop as often as possible.
 */
void stream_poll();

#endif // STREAM_H
