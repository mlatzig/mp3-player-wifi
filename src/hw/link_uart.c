#include "mp3pw/link_uart.h"

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/structs/nvic.h"
#include "hardware/uart.h"
#include "pico/stdlib.h"

#include "mp3pw/frame.h"

#define LINK_UART      uart1
#define LINK_UART_IRQ  UART1_IRQ
#define LINK_TX_PIN    8
#define LINK_RX_PIN    9
#define LINK_BAUD      921600
#define LINK_RX_PRIO   0x40
#define RXQ_SIZE       512u    /* power of two */

static stream_host_t *s_host;
static uint32_t s_baud;
static uint s_dma_ch;
static uint s_sw_irq;
static uint8_t s_txbuf[SH_MAX_N + FRAME_OVERHEAD];
static uint32_t s_lock_mask;   /* NVIC bits of the software IRQ and DMA_IRQ_1 */

/* stage 1: ISR -> ring of (byte, time) pairs; the time is the low 32 bits of the microsecond timer */
static uint8_t s_rxq_byte[RXQ_SIZE];
static uint32_t s_rxq_us[RXQ_SIZE];
static volatile uint32_t s_rxq_head, s_rxq_tail;
static volatile uint32_t s_rx_errors;

/* ---- stage 1: UART1 interrupt (priority 0x40): only drain the FIFO and pend the software IRQ ---- */
static void __not_in_flash_func(uart_isr)(void)
{
    uint32_t us = time_us_32();
    bool any = false;
    while (uart_is_readable(LINK_UART)) {
        uint32_t dr = uart_get_hw(LINK_UART)->dr;
        if (dr & 0xF00u)
            s_rx_errors++;
        if (dr & 0x700u)
            continue;   /* framing/parity/break: the byte is garbage; overrun (OE) bytes are valid data */
        uint32_t head = s_rxq_head;
        if (head - __atomic_load_n(&s_rxq_tail, __ATOMIC_ACQUIRE) >= RXQ_SIZE) {
            s_rx_errors++;   /* queue full: drop */
            continue;
        }
        s_rxq_byte[head & (RXQ_SIZE - 1)] = (uint8_t)dr;
        s_rxq_us[head & (RXQ_SIZE - 1)] = us;
        __atomic_store_n(&s_rxq_head, head + 1, __ATOMIC_RELEASE);
        any = true;
    }
    if (any)
        nvic_hw->ispr = 1u << s_sw_irq;
}

/* ---- stage 2: software IRQ (default priority): parser + TX pump ---- */

/* Milliseconds for a stored low-32 microsecond stamp (the stamp is at most a few ms old) */
static uint32_t __not_in_flash_func(stamp_to_ms)(uint32_t us_low)
{
    uint64_t now = time_us_64();
    uint64_t t = (now & ~0xFFFFFFFFull) | us_low;
    if (t > now)
        t -= 0x100000000ull;
    return (uint32_t)(t / 1000u);
}

static void __not_in_flash_func(drain_rx)(void)
{
    uint32_t tail = s_rxq_tail;
    while (tail != __atomic_load_n(&s_rxq_head, __ATOMIC_ACQUIRE)) {
        uint8_t b = s_rxq_byte[tail & (RXQ_SIZE - 1)];
        uint32_t ms = stamp_to_ms(s_rxq_us[tail & (RXQ_SIZE - 1)]);
        tail++;
        __atomic_store_n(&s_rxq_tail, tail, __ATOMIC_RELEASE);
        sh_rx(s_host, &b, 1, ms);
    }
}

/* Starts the next frame if the DMA channel is idle. Callers: software IRQ, DMA IRQ (same priority) and the main
   loop with both masked, so never concurrently. */
static void __not_in_flash_func(tx_pump)(void)
{
    if (dma_channel_is_busy(s_dma_ch))
        return;
    uint32_t n = sh_next_frame(s_host, s_txbuf);
    if (n == 0)
        return;
    dma_channel_set_read_addr(s_dma_ch, s_txbuf, false);
    dma_channel_set_trans_count(s_dma_ch, n, true);
}

static void __not_in_flash_func(sw_irq_handler)(void)
{
    drain_rx();
    tx_pump();
}

static void __not_in_flash_func(dma_irq_handler)(void)
{
    if (dma_irqn_get_channel_status(1, s_dma_ch)) {
        dma_irqn_acknowledge_channel(1, s_dma_ch);
        tx_pump();
    }
}

/* Direct ICER/ISER writes: irq_set_enabled(true) clears the pending bit first and would lose a wakeup */
void link_uart_lock(void)
{
    nvic_hw->icer = s_lock_mask;
}

void link_uart_unlock(void)
{
    nvic_hw->iser = s_lock_mask;
    if (s_rxq_tail != __atomic_load_n(&s_rxq_head, __ATOMIC_ACQUIRE))
        nvic_hw->ispr = 1u << s_sw_irq;   /* bytes arrived while locked */
}

void link_uart_kick(void)
{
    link_uart_lock();
    tx_pump();
    link_uart_unlock();
}

void link_uart_tick(void)
{
    link_uart_lock();
    drain_rx();              /* sh_rx first, then sh_tick */
    sh_tick(s_host, stamp_to_ms(time_us_32()));   /* time taken after the drain: never earlier than the rx stamps */
    tx_pump();
    link_uart_unlock();
}

void link_uart_wait_tx_idle(void)
{
    uint32_t t0 = time_us_32();
    while (dma_channel_is_busy(s_dma_ch) && time_us_32() - t0 < 50000)
        tight_loop_contents();
    uart_tx_wait_blocking(LINK_UART);
}

uint32_t link_uart_rx_errors(void)
{
    return s_rx_errors;
}

uint32_t link_uart_baud(void)
{
    return s_baud;
}

void link_uart_start(stream_host_t *h)
{
    s_host = h;

    s_baud = uart_init(LINK_UART, LINK_BAUD);
    gpio_set_function(LINK_TX_PIN, GPIO_FUNC_UART);
    gpio_set_function(LINK_RX_PIN, GPIO_FUNC_UART);
    uart_set_format(LINK_UART, 8, 1, UART_PARITY_NONE);
    uart_set_fifo_enabled(LINK_UART, true);
    gpio_pull_up(LINK_RX_PIN);          /* an unconnected RX line must not produce break errors */

    /* TX: one DMA channel paced by the UART TX DREQ */
    s_dma_ch = (uint)dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(s_dma_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, uart_get_dreq(LINK_UART, true));
    dma_channel_configure(s_dma_ch, &c, &uart_get_hw(LINK_UART)->dr, s_txbuf, 0, false);
    dma_irqn_acknowledge_channel(1, s_dma_ch);
    dma_irqn_set_channel_enabled(1, s_dma_ch, true);
    irq_add_shared_handler(DMA_IRQ_1, dma_irq_handler, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
    irq_set_priority(DMA_IRQ_1, PICO_DEFAULT_IRQ_PRIORITY);
    irq_set_enabled(DMA_IRQ_1, true);

    /* stage 2: software IRQ at the default (lower) priority */
    s_sw_irq = (uint)user_irq_claim_unused(true);
    s_lock_mask = (1u << s_sw_irq) | (1u << DMA_IRQ_1);
    irq_set_exclusive_handler(s_sw_irq, sw_irq_handler);
    irq_set_priority(s_sw_irq, PICO_DEFAULT_IRQ_PRIORITY);
    irq_set_enabled(s_sw_irq, true);

    /* stage 1: UART RX interrupt at higher priority */
    irq_set_exclusive_handler(LINK_UART_IRQ, uart_isr);
    irq_set_priority(LINK_UART_IRQ, LINK_RX_PRIO);
    irq_set_enabled(LINK_UART_IRQ, true);
    uart_set_irq_enables(LINK_UART, true, false);   /* RX + RX timeout */
}
