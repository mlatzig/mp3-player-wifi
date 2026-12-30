#ifndef MP3PW_LINK_UART_H
#define MP3PW_LINK_UART_H

#include <stdbool.h>
#include <stdint.h>

#include "mp3pw/stream_host.h"

/* UART1 (TX GP8, RX GP9, 921600 8N1): RX interrupt -> small (byte, time) ring -> software IRQ -> sh_rx,
   TX via DMA from sh_next_frame. */
void link_uart_start(stream_host_t *h);
/* Call after the source got new data or a command was queued: starts TX if idle (safe from the main loop) */
void link_uart_kick(void);
uint32_t link_uart_rx_errors(void);   /* UART framing/overrun/break errors seen + dropped RX bytes */
uint32_t link_uart_baud(void);        /* actual baud rate returned by uart_init */

/* Main loop access to the stream host: between lock and unlock the software IRQ and the DMA IRQ are masked, so
   sh_* calls never run concurrently with the interrupt side. unlock does not start TX (call link_uart_kick). */
void link_uart_lock(void);
void link_uart_unlock(void);
/* Locked: process received bytes (sh_rx), then sh_tick (time taken inside), then start TX. Call at least every 100 ms. */
void link_uart_tick(void);
/* Waits (bounded) until the TX DMA is idle and the UART has shifted out the last byte */
void link_uart_wait_tx_idle(void);

#endif
