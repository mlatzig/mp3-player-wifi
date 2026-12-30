// #######################################################################
// ###                                                                 ###
// ###              Serial Stream Protocol (device side)               ###
// ###                                                                 ###
// ### Contract: docs/stream-protocol.md (v1)                          ###
// ###                                                                 ###
// ### RX: the USART RX ISR runs the frame state machine and writes    ###
// ###     a chunk's payload directly into its slot. A slot moves      ###
// ###     EMPTY -> WAIT (main: R sent) -> RX (ISR: header ok) ->      ###
// ###     FULL (ISR: CRC ok) -> EMPTY (main: fed to the STA013).      ###
// ### TX: polled from the main loop (R, A, H, E, T).                  ###
// ### Time: Timer1 free running at F_CPU/1024 (69.4 us per tick).     ###
// ###                                                                 ###
// #######################################################################
#include "stream.h"
#include "pindef.h"
#include "core.h"
#include "crc8.h"
#include "mp3.h"

#include <stdint.h>
#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/pgmspace.h>
#include <util/atomic.h>
#include <util/setbaud.h>

/************************************************************************/
/* Definitions                                                          */
/************************************************************************/

// === Frame ===
#define STREAM_SYNC             0xA5        // frame start
#define STREAM_CMD_MAX          8           // max. payload of a command frame C

// frame types
#define STREAM_TYPE_DATA        'D'         // host: data chunk
#define STREAM_TYPE_FINAL       'F'         // host: final chunk
#define STREAM_TYPE_CMD         'C'         // host: command
#define STREAM_TYPE_REQUEST     'R'         // device: request chunk
#define STREAM_TYPE_ANSWER      'A'         // device: answer to a command
#define STREAM_TYPE_HELLO       'H'         // device: hello after reset
#define STREAM_TYPE_END         'E'         // device: end of stream
#define STREAM_TYPE_TEXT        'T'         // device: debug text

// commands
#define STREAM_CMD_INFO         'I'
#define STREAM_CMD_PLAY         'P'
#define STREAM_CMD_STOP         'X'
#define STREAM_CMD_PAUSE        'Z'
#define STREAM_CMD_VOLUME       'V'
#define STREAM_CMD_STATUS       'S'

// results
#define STREAM_RES_OK           0           // OK
#define STREAM_RES_UNKNOWN      1           // unknown command
#define STREAM_RES_BAD_ARG      2           // bad argument / wrong length
#define STREAM_RES_STATE        3           // not possible in this state
#define STREAM_RES_STA013       4           // STA013 error

// === Timing (Timer1 ticks of 1024/F_CPU) ===
#ifndef STREAM_GAP_MS
# define STREAM_GAP_MS          2           // contract: 2 ms (build switch for tests, e.g. 20)
#endif
#define STREAM_TICK_HZ          (F_CPU/1024)
#define STREAM_GAP_TICKS        ((STREAM_TICK_HZ*STREAM_GAP_MS+999)/1000)   // max. gap inside a frame
#define STREAM_RETRY_TICKS      ((STREAM_TICK_HZ*30)/1000)          // T_RETRY = 30 ms

// === RX states ===
#define STREAM_RX_HUNT          0           // waiting for SYNC
#define STREAM_RX_TYPE          1           // waiting for TYPE
#define STREAM_RX_ARG           2           // waiting for ARG
#define STREAM_RX_LEN           3           // waiting for LEN
#define STREAM_RX_DATA          4           // payload is stored
#define STREAM_RX_SINK          5           // payload is dropped (duplicate, busy)
#define STREAM_RX_CRC           6           // waiting for CRC

// === Slot states ===
#define STREAM_SLOT_EMPTY       0           // not requested
#define STREAM_SLOT_WAIT        1           // requested, not received
#define STREAM_SLOT_RX          2           // being received by the ISR
#define STREAM_SLOT_FULL        3           // received, waiting to be fed
#define STREAM_SLOT_NONE        0xFF        // no slot claimed by the ISR

// === Play states (status byte) ===
#define STREAM_STATE_IDLE       0
#define STREAM_STATE_BUFFERING  1
#define STREAM_STATE_PLAYING    2
#define STREAM_STATE_PAUSED     3
#define STREAM_STATE_DRAINING   4

// === Misc ===
#define STREAM_SLOT_MASK        (STREAM_WINDOW-1)
#define STREAM_VOLUME_DEFAULT   0           // 0 dB attenuation (contract: default may be 0)
#define STREAM_TX_BUF_SIZE      24          // answer payload buffer (status incl. diagnostics)

// === Diagnostics (discard reasons, appended to the status answer) ===
#define STREAM_DIAG_CRC         0           // CRC mismatch
#define STREAM_DIAG_HEADER      1           // unknown TYPE or bad LEN
#define STREAM_DIAG_GAP         2           // gap > STREAM_GAP_MS seen by the ISR
#define STREAM_DIAG_WATCH       3           // frame stuck, aborted by the main loop
#define STREAM_DIAG_FE          4           // UART frame error (also outside frames)
#define STREAM_DIAG_DOR         5           // UART data overrun (also outside frames)
#define STREAM_DIAG_NUM         6

#if (STREAM_WINDOW&STREAM_SLOT_MASK)||(STREAM_WINDOW<2)||(STREAM_WINDOW>64)
# error "STREAM_WINDOW must be a power of two in 2..64"
#endif
#if (STREAM_RX_DATA&1)||(STREAM_RX_SINK!=STREAM_RX_DATA+1)||(STREAM_RX_CRC!=STREAM_RX_SINK+1)
# error "RX fast path (ISR) needs DATA even, SINK = DATA+1, CRC = SINK+1"
#endif

/************************************************************************/
/* SRAM                                                                 */
/************************************************************************/

// slots (shared with the RX ISR)
static uint8_t g_stream_buf[STREAM_WINDOW][STREAM_CHUNK_SIZE];      // chunk data
static volatile uint8_t g_stream_slot_state[STREAM_WINDOW];         // STREAM_SLOT_xxx
static volatile uint8_t g_stream_slot_seq[STREAM_WINDOW];           // sequence number requested
static volatile uint8_t g_stream_slot_len[STREAM_WINDOW];           // bytes received
static uint16_t g_stream_slot_time[STREAM_WINDOW];                  // tick of the last request

// receiver (RX ISR; the main loop only touches it with interrupts off)
static volatile uint8_t g_stream_rx_state;  // STREAM_RX_xxx
static volatile uint8_t g_stream_rx_slot;   // claimed slot or STREAM_SLOT_NONE
static volatile uint16_t g_stream_rx_time;  // tick of the last byte
static uint8_t g_stream_rx_type;            // TYPE of the current frame
static uint8_t g_stream_rx_arg;             // ARG of the current frame
static uint8_t g_stream_rx_len;             // LEN of the current frame
static uint8_t g_stream_rx_cnt;             // payload bytes still to come
static uint8_t g_stream_rx_crc;             // running CRC
static uint8_t* g_stream_rx_ptr;            // payload write pointer
static bool g_stream_rx_store;              // flag: payload is stored (commit on CRC ok)

// results of the receiver
static volatile uint8_t g_stream_final;     // flag: F received
static volatile uint8_t g_stream_final_seq; // sequence number of F
static volatile uint8_t g_stream_cmd_pending;   // flag: command waiting
static volatile uint8_t g_stream_cmd_code;  // command code (ARG)
static volatile uint8_t g_stream_cmd_len;   // command payload length
static uint8_t g_stream_cmd_buf[STREAM_CMD_MAX];                    // command payload
static volatile uint16_t g_stream_discarded;    // discarded frames since reset
static volatile uint16_t g_stream_diag[STREAM_DIAG_NUM];          // discard reasons since reset

// player (main loop)
static uint8_t g_stream_ident;              // STA013 IDENT (0xAC = ok)
static uint8_t g_stream_state;              // STREAM_STATE_IDLE/BUFFERING/PLAYING
static bool g_stream_paused;                // flag: paused (Z 1)
static bool g_stream_final_done;            // flag: requests beyond F cancelled
static bool g_stream_in_gap;                // flag: underrun counted for this gap
static uint8_t g_stream_play_seq;           // sequence number being fed
static uint8_t g_stream_play_pos;           // byte position inside it
static uint16_t g_stream_underruns;         // underruns since P
static uint16_t g_stream_repeats;           // repeated requests since P
static uint8_t g_stream_volume;             // attenuation (V)
static uint8_t g_stream_tx_buf[STREAM_TX_BUF_SIZE];                 // answer payload

/************************************************************************/
/* Data                                                                 */
/************************************************************************/
const char STREAM_FIRMWARE_ID[] PROGMEM = {"MP3Player 1.1d"};
const char STREAM_TEXT_IDENT[] PROGMEM = {"STA013 ident %02X"};

/************************************************************************/
/* Prototypes                                                           */
/************************************************************************/

/**
 * Reads Timer1 (the 16-bit read is not atomic against the RX ISR).
 *
 * @return The current tick.
 */
static uint16_t _stream_now();

/**
 * Sends one frame (polled).
 *
 * @param type (I) The TYPE.
 * @param arg (I) The ARG.
 * @param data (I) The payload (SRAM), may be NULL if len is 0.
 * @param len (I) The payload length.
 */
static void _stream_send(uint8_t type, uint8_t arg, const uint8_t* data, uint8_t len);

/**
 * Sends one byte (polled).
 *
 * @param b (I) The byte.
 */
static void _stream_put(uint8_t b);

/**
 * Sends a debug text frame T with a formatted string.
 *
 * @param format (I) The format string (PROGMEM).
 * @param arg (I) The single 16-bit argument.
 */
static void _stream_text(const char* format, uint16_t arg);

/**
 * Builds the info payload (as answer to I, without result byte).
 *
 * @param buf (O) The buffer.
 * @param max (I) The size of the buffer.
 * @return The length.
 */
static uint8_t _stream_info(uint8_t* buf, uint8_t max);

/**
 * Empties all slots and resets the player (interrupts off inside).
 */
static void _stream_reset();

/**
 * Requests the chunk for a slot (sets WAIT, sends R).
 *
 * @param slot (I) The slot.
 * @param seq (I) The sequence number.
 * @param now (I) The current tick.
 */
static void _stream_request(uint8_t slot, uint8_t seq, uint16_t now);

/**
 * Aborts a frame stuck in the receiver (no byte for > STREAM_GAP_MS).
 *
 * Reads the timer itself with interrupts off.
 */
static void _stream_rx_watch();

/**
 * Handles a received command and sends the answer A.
 *
 * @param now (I) The current tick.
 */
static void _stream_command(uint16_t now);

/**
 * Cancels the requests beyond the final chunk F.
 */
static void _stream_final_cancel();

/**
 * Repeats every request that is older than T_RETRY.
 *
 * @param now (I) The current tick.
 */
static void _stream_retry(uint16_t now);

/**
 * Feeds the STA013 from the slots, requests the next chunks, sends E.
 *
 * @param now (I) The current tick.
 */
static void _stream_feed(uint16_t now);

/**
 * Checks TYPE byte (ISR helper).
 *
 * @param b (I) The byte after SYNC.
 * @return The next RX state.
 */
static inline uint8_t _stream_rx_type(uint8_t b) __attribute__((always_inline));

/**
 * Drops the current frame: releases a claimed slot (ISR helper).
 */
static inline void _stream_rx_abort() __attribute__((always_inline));

/**
 * USART RX, complete frame state machine (slow path of the RX ISR).
 *
 * Entered by a jump from the naked RX ISR with all registers and SREG
 * as at interrupt entry; saves what it uses itself and ends with reti.
 * Handles header bytes, CRC bytes, errors and gaps.
 */
extern "C" void __vector_stream_rx_slow() __attribute__((signal, used, noinline));

/************************************************************************/
/* Public                                                               */
/************************************************************************/

// Initializes module: UART, timebase (Timer1), slots.
void stream_init(uint8_t ident) {
    g_stream_ident=ident;
    g_stream_volume=STREAM_VOLUME_DEFAULT;
    g_stream_state=STREAM_STATE_IDLE;
    g_stream_discarded=0;
    for (uint8_t i=0;i<STREAM_DIAG_NUM;i++) {
        g_stream_diag[i]=0;
    }
    g_stream_cmd_pending=0;
    g_stream_rx_state=STREAM_RX_HUNT;
    g_stream_rx_slot=STREAM_SLOT_NONE;
    _stream_reset();

    // timer1: free running, F_CPU/1024
    TCCR1A=0;
    TCCR1B=(1<<CS12)|(1<<CS10);

    // UART: 8N1, RX interrupt (BAUD from the project: 921600 or 460800)
    PORTD|=PIND_RXD;                        // pull-up while no adapter is attached
    DDRD|=PIND_TXD;
    DDRD&=~PIND_RXD;
    UBRR0H=UBRRH_VALUE;
    UBRR0L=UBRRL_VALUE;
#if USE_2X
    UCSR0A|=(1<<U2X0);
#else
    UCSR0A&=~(1<<U2X0);
#endif
    UCSR0C=(1<<UCSZ01)|(1<<UCSZ00);
    UCSR0B=(1<<RXCIE0)|(1<<RXEN0)|(1<<TXEN0);
}

// Sends the hello frame H (and a T line with the STA013 state).
void stream_hello() {
    uint8_t len=_stream_info(g_stream_tx_buf,STREAM_TX_BUF_SIZE);
    _stream_send(STREAM_TYPE_HELLO,0,g_stream_tx_buf,len);
    _stream_text(STREAM_TEXT_IDENT,g_stream_ident);
}

// Does the stream work: commands, requests, retries, feeding the STA013.
void stream_poll() {
    uint16_t now=_stream_now();
    _stream_rx_watch();
    if (g_stream_cmd_pending) {
        _stream_command(now);
    }
    if (STREAM_STATE_IDLE==g_stream_state) {
        return;
    }
    if (g_stream_final&&(!g_stream_final_done)) {
        _stream_final_cancel();
    }
    _stream_retry(now);
    _stream_feed(now);
}

/************************************************************************/
/* Private                                                              */
/************************************************************************/

// Reads Timer1.
static uint16_t _stream_now() {
    uint16_t t;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        t=TCNT1;
    }
    return t;
}

// Sends one frame (polled).
static void _stream_send(uint8_t type, uint8_t arg, const uint8_t* data, uint8_t len) {
    uint8_t crc=crc8_step(0,type);
    crc=crc8_step(crc,arg);
    crc=crc8_step(crc,len);
    crc=crc8_calc(data,len,crc);
    _stream_put(STREAM_SYNC);
    _stream_put(type);
    _stream_put(arg);
    _stream_put(len);
    for (uint8_t i=0;i<len;i++) {
        _stream_put(data[i]);
    }
    _stream_put(crc);
}

// Sends one byte (polled).
static void _stream_put(uint8_t b) {
    while (!(UCSR0A&(1<<UDRE0)));
    UDR0=b;
}

// Sends a debug text frame T with a formatted string.
static void _stream_text(const char* format, uint16_t arg) {
    core_sprintf(g_core_str_buf,format,arg);
    _stream_send(STREAM_TYPE_TEXT,0,(const uint8_t*)g_core_str_buf,core_strlen(g_core_str_buf));
}

// Builds the info payload.
static uint8_t _stream_info(uint8_t* buf, uint8_t max) {
    uint8_t len=0;
    buf[len++]=STREAM_PROTO_VERSION;
    buf[len++]=STREAM_CHUNK_SIZE;
    buf[len++]=STREAM_WINDOW;
    const char* id=STREAM_FIRMWARE_ID;
    uint8_t c;
    while ((len<max)&&((c=pgm_read_byte(id++))!=0)) {
        buf[len++]=c;
    }
    return len;
}

// Empties all slots and resets the player.
static void _stream_reset() {
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        for (uint8_t i=0;i<STREAM_WINDOW;i++) {
            g_stream_slot_state[i]=STREAM_SLOT_EMPTY;
        }
        g_stream_final=0;
    }
    g_stream_final_done=false;
    g_stream_paused=false;
    g_stream_in_gap=false;
    g_stream_play_seq=0;
    g_stream_play_pos=0;
}

// Requests the chunk for a slot.
static void _stream_request(uint8_t slot, uint8_t seq, uint16_t now) {
    g_stream_slot_seq[slot]=seq;            // seq before state: the ISR checks state first
    g_stream_slot_time[slot]=now;
    g_stream_slot_state[slot]=STREAM_SLOT_WAIT;
    _stream_send(STREAM_TYPE_REQUEST,seq,0,0);
}

// Aborts a frame stuck in the receiver.
static void _stream_rx_watch() {
    if (STREAM_RX_HUNT==g_stream_rx_state) {
        return;
    }
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        // read the timer HERE: a tick taken before the block can be older than rx_time
        uint16_t now=TCNT1;
        if ((STREAM_RX_HUNT!=g_stream_rx_state)&&((uint16_t)(now-g_stream_rx_time)>STREAM_GAP_TICKS)) {
            _stream_rx_abort();
            g_stream_rx_state=STREAM_RX_HUNT;
            g_stream_discarded++;
            g_stream_diag[STREAM_DIAG_WATCH]++;
        }
    }
}

// Handles a received command and sends the answer A.
static void _stream_command(uint16_t now) {
    uint8_t code=g_stream_cmd_code;
    uint8_t len=g_stream_cmd_len;
    uint8_t arg0=g_stream_cmd_buf[0];
    g_stream_cmd_pending=0;                 // the ISR may store the next command now

    uint8_t* buf=g_stream_tx_buf;
    uint8_t res=STREAM_RES_OK;
    uint8_t num=1;
    switch (code) {
        case STREAM_CMD_INFO:
            if (len) {
                res=STREAM_RES_BAD_ARG;
                break;
            }
            num+=_stream_info(&buf[1],STREAM_TX_BUF_SIZE-1);
            break;

        case STREAM_CMD_PLAY:
            if (len) {
                res=STREAM_RES_BAD_ARG;
                break;
            }
            if (MP3_STA_IDENT_VALUE!=g_stream_ident) {
                res=STREAM_RES_STA013;
                break;
            }
            _stream_reset();
            g_stream_underruns=0;
            g_stream_repeats=0;
            mp3_start(g_stream_volume);
            g_stream_state=STREAM_STATE_BUFFERING;
            buf[0]=res;
            _stream_send(STREAM_TYPE_ANSWER,code,buf,1);
            for (uint8_t i=0;i<STREAM_WINDOW;i++) {
                _stream_request(i,i,now);
            }
            return;

        case STREAM_CMD_STOP:
            if (len) {
                res=STREAM_RES_BAD_ARG;
                break;
            }
            _stream_reset();
            if (STREAM_STATE_IDLE!=g_stream_state) {
                mp3_stop();
            }
            g_stream_state=STREAM_STATE_IDLE;
            break;

        case STREAM_CMD_PAUSE:
            if ((1!=len)||(arg0>1)) {
                res=STREAM_RES_BAD_ARG;
                break;
            }
            if (STREAM_STATE_IDLE==g_stream_state) {
                res=STREAM_RES_STATE;
                break;
            }
            g_stream_paused=arg0;
            mp3_set_play(!arg0);
            break;

        case STREAM_CMD_VOLUME:
            if (1!=len) {
                res=STREAM_RES_BAD_ARG;
                break;
            }
            g_stream_volume=arg0;
            if (MP3_STA_IDENT_VALUE==g_stream_ident) {
                mp3_set_volume(arg0);
            }
            break;

        case STREAM_CMD_STATUS: {
            if (len) {
                res=STREAM_RES_BAD_ARG;
                break;
            }
            uint8_t state=g_stream_state;
            if (STREAM_STATE_IDLE!=state) {
                if (g_stream_paused) {
                    state=STREAM_STATE_PAUSED;
                } else if (g_stream_final) {
                    state=STREAM_STATE_DRAINING;
                }
            }
            uint8_t filled=0;
            for (uint8_t i=0;i<STREAM_WINDOW;i++) {
                if (STREAM_SLOT_FULL==g_stream_slot_state[i]) {
                    filled++;
                }
            }
            uint16_t discarded;
            ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
                discarded=g_stream_discarded;
            }
            buf[num++]=state;
            buf[num++]=filled;
            buf[num++]=(uint8_t)g_stream_underruns;
            buf[num++]=(uint8_t)(g_stream_underruns>>8);
            buf[num++]=(uint8_t)discarded;
            buf[num++]=(uint8_t)(discarded>>8);
            buf[num++]=(uint8_t)g_stream_repeats;
            buf[num++]=(uint8_t)(g_stream_repeats>>8);
            buf[num++]=(MP3_STA_IDENT_VALUE==g_stream_ident) ? mp3_error_code() : 0xFF;
            for (uint8_t i=0;i<STREAM_DIAG_NUM;i++) {
                uint16_t v;
                ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
                    v=g_stream_diag[i];
                }
                buf[num++]=(uint8_t)v;
                buf[num++]=(uint8_t)(v>>8);
            }
            break;
        }

        default:
            res=STREAM_RES_UNKNOWN;
            break;
    }
    if (res) {
        num=1;
    }
    buf[0]=res;
    _stream_send(STREAM_TYPE_ANSWER,code,buf,num);
}

// Cancels the requests beyond the final chunk F.
static void _stream_final_cancel() {
    g_stream_final_done=true;
    uint8_t dist=(uint8_t)(g_stream_final_seq-g_stream_play_seq);
    for (uint8_t i=0;i<STREAM_WINDOW;i++) {
        // a race with the ISR claiming this slot is harmless: it commits only an RX slot
        if ((STREAM_SLOT_WAIT==g_stream_slot_state[i])&&((uint8_t)(g_stream_slot_seq[i]-g_stream_play_seq)>dist)) {
            g_stream_slot_state[i]=STREAM_SLOT_EMPTY;
        }
    }
}

// Repeats every request that is older than T_RETRY.
static void _stream_retry(uint16_t now) {
    for (uint8_t i=0;i<STREAM_WINDOW;i++) {
        if ((STREAM_SLOT_WAIT==g_stream_slot_state[i])&&((uint16_t)(now-g_stream_slot_time[i])>=STREAM_RETRY_TICKS)) {
            g_stream_slot_time[i]=now;
            g_stream_repeats++;
            _stream_send(STREAM_TYPE_REQUEST,g_stream_slot_seq[i],0,0);
        }
    }
}

// Feeds the STA013 from the slots, requests the next chunks, sends E.
static void _stream_feed(uint16_t now) {
    // prebuffer: all W slots full or F received
    if (STREAM_STATE_BUFFERING==g_stream_state) {
        if (!g_stream_final) {
            for (uint8_t i=0;i<STREAM_WINDOW;i++) {
                if (STREAM_SLOT_FULL!=g_stream_slot_state[i]) {
                    return;
                }
            }
        }
        g_stream_state=STREAM_STATE_PLAYING;
    }
    if (g_stream_paused) {
        return;
    }

    // current slot
    uint8_t seq=g_stream_play_seq;
    uint8_t slot=seq&STREAM_SLOT_MASK;
    if (STREAM_SLOT_FULL!=g_stream_slot_state[slot]) {
        if (!g_stream_in_gap) {
            g_stream_underruns++;
            g_stream_in_gap=true;
        }
        return;
    }
    g_stream_in_gap=false;
    uint8_t len=g_stream_slot_len[slot];
    if (g_stream_play_pos<len) {
        g_stream_play_pos+=mp3_feed(&g_stream_buf[slot][g_stream_play_pos],len-g_stream_play_pos);
        if (g_stream_play_pos<len) {
            return;
        }
    }

    // slot consumed
    g_stream_play_pos=0;
    g_stream_slot_state[slot]=STREAM_SLOT_EMPTY;
    if (g_stream_final&&(seq==g_stream_final_seq)) {
        _stream_send(STREAM_TYPE_END,seq,0,0);
        _stream_reset();
        g_stream_state=STREAM_STATE_IDLE;
        return;
    }
    g_stream_play_seq=seq+1;
    if (!g_stream_final) {
        _stream_request(slot,(uint8_t)(seq+STREAM_WINDOW),now);
    }
}

// Checks TYPE byte (ISR helper).
static inline uint8_t _stream_rx_type(uint8_t b) {
    if ((STREAM_TYPE_DATA==b)||(STREAM_TYPE_FINAL==b)||(STREAM_TYPE_CMD==b)) {
        g_stream_rx_type=b;
        g_stream_rx_crc=crc8_step(0,b);
        return STREAM_RX_ARG;
    }
    g_stream_discarded++;
    g_stream_diag[STREAM_DIAG_HEADER]++;
    return (STREAM_SYNC==b) ? STREAM_RX_TYPE : STREAM_RX_HUNT;
}

// Drops the current frame: releases a claimed slot (ISR helper).
static inline void _stream_rx_abort() {
    uint8_t slot=g_stream_rx_slot;
    if (STREAM_SLOT_NONE!=slot) {
        if (STREAM_SLOT_RX==g_stream_slot_state[slot]) {
            g_stream_slot_state[slot]=STREAM_SLOT_WAIT;
        }
        g_stream_rx_slot=STREAM_SLOT_NONE;
    }
}

/************************************************************************/
/* ISR                                                                  */
/************************************************************************/

// USART RX: fast path for payload bytes, everything else in the slow path.
//
// The C version of this ISR costs ~152 cycles per byte (15 registers saved)
// against a budget of 160 cycles at 921600 Baud; this path needs ~94 and
// leaves the main loop enough time to feed the STA013 during a burst.
// Conditions (else jump to the slow path): state DATA or SINK, no frame or
// overrun error, gap since the last byte <= STREAM_GAP_TICKS.
ISR(USART_RX_vect, ISR_NAKED) {
    asm volatile (
        "push r24"                              "\n\t"
        "in r24,__SREG__"                       "\n\t"
        "push r24"                              "\n\t"
        "push r25"                              "\n\t"
        "push r30"                              "\n\t"
        "push r31"                              "\n\t"
        "lds r25,%[state]"                      "\n\t"
        "cpi r25,%[st_data]"                    "\n\t"
        "brlo 9f"                               "\n\t"
        "cpi r25,%[st_crc]"                     "\n\t"
        "brsh 9f"                               "\n\t"
        "lds r24,%[ucsra]"                      "\n\t"
        "andi r24,%[errmask]"                   "\n\t"
        "brne 9f"                               "\n\t"
        "bst r25,0"                             "\n\t"     // T = 1: SINK (payload is dropped)
        "lds r24,%[time]"                       "\n\t"
        "lds r25,%[time]+1"                     "\n\t"
        "lds r30,%[tcntl]"                      "\n\t"     // low byte first (TEMP register)
        "lds r31,%[tcnth]"                      "\n\t"
        "sub r30,r24"                           "\n\t"     // Z = now - last
        "sbc r31,r25"                           "\n\t"
        "subi r30,lo8(%[gap]+1)"                "\n\t"
        "sbci r31,hi8(%[gap]+1)"                "\n\t"
        "brlo 3f"                               "\n\t"     // gap <= STREAM_GAP_TICKS: go on
        "9:"                                    "\n\t"     // slow path (within branch range)
        "pop r31"                               "\n\t"
        "pop r30"                               "\n\t"
        "pop r25"                               "\n\t"
        "pop r24"                               "\n\t"
        "out __SREG__,r24"                      "\n\t"
        "pop r24"                               "\n\t"
        "jmp %x[slow]"                          "\n\t"
        "3:"                                    "\n\t"
        "subi r30,lo8(-(%[gap]+1))"             "\n\t"     // Z = now - last again
        "sbci r31,hi8(-(%[gap]+1))"             "\n\t"
        "add r30,r24"                           "\n\t"     // Z = now
        "adc r31,r25"                           "\n\t"
        "sts %[time],r30"                       "\n\t"
        "sts %[time]+1,r31"                     "\n\t"
        "lds r24,%[udr]"                        "\n\t"
        "brts 1f"                               "\n\t"
        "lds r30,%[ptr]"                        "\n\t"
        "lds r31,%[ptr]+1"                      "\n\t"
        "st Z+,r24"                             "\n\t"
        "sts %[ptr],r30"                        "\n\t"
        "sts %[ptr]+1,r31"                      "\n\t"
        "1:"                                    "\n\t"
        "lds r30,%[crc]"                        "\n\t"     // crc = CRC8_TABLE[crc^b]
        "eor r30,r24"                           "\n\t"
        "ldi r31,0"                             "\n\t"
        "subi r30,lo8(-(%[table]))"             "\n\t"
        "sbci r31,hi8(-(%[table]))"             "\n\t"
        "lpm r30,Z"                             "\n\t"
        "sts %[crc],r30"                        "\n\t"
        "lds r24,%[cnt]"                        "\n\t"
        "dec r24"                               "\n\t"
        "sts %[cnt],r24"                        "\n\t"
        "brne 2f"                               "\n\t"
        "ldi r24,%[st_crc]"                     "\n\t"
        "sts %[state],r24"                      "\n\t"
        "2:"                                    "\n\t"
        "pop r31"                               "\n\t"
        "pop r30"                               "\n\t"
        "pop r25"                               "\n\t"
        "pop r24"                               "\n\t"
        "out __SREG__,r24"                      "\n\t"
        "pop r24"                               "\n\t"
        "reti"                                  "\n\t"
        :
        : [state] "i" (&g_stream_rx_state),
          [time] "i" (&g_stream_rx_time),
          [ptr] "i" (&g_stream_rx_ptr),
          [crc] "i" (&g_stream_rx_crc),
          [cnt] "i" (&g_stream_rx_cnt),
          [table] "i" (CRC8_TABLE),
          [slow] "i" (__vector_stream_rx_slow),
          [ucsra] "n" (_SFR_MEM_ADDR(UCSR0A)),
          [udr] "n" (_SFR_MEM_ADDR(UDR0)),
          [tcntl] "n" (_SFR_MEM_ADDR(TCNT1L)),
          [tcnth] "n" (_SFR_MEM_ADDR(TCNT1H)),
          [errmask] "n" ((1<<FE0)|(1<<DOR0)),
          [gap] "n" (STREAM_GAP_TICKS),
          [st_data] "n" (STREAM_RX_DATA),
          [st_crc] "n" (STREAM_RX_CRC)
    );
}

// USART RX, complete frame state machine (slow path of the RX ISR).
void __vector_stream_rx_slow() {
    uint8_t err=UCSR0A&((1<<FE0)|(1<<DOR0));
    uint8_t b=UDR0;
    uint16_t now=TCNT1;
    uint8_t st=g_stream_rx_state;
    if (err&(1<<FE0)) {
        g_stream_diag[STREAM_DIAG_FE]++;
    } else if (err) {
        g_stream_diag[STREAM_DIAG_DOR]++;
    }
    if (STREAM_RX_HUNT!=st) {
        bool gap=((uint16_t)(now-g_stream_rx_time)>STREAM_GAP_TICKS);
        if (err||gap) {
            _stream_rx_abort();
            g_stream_discarded++;
            if (!err) {
                g_stream_diag[STREAM_DIAG_GAP]++;
            }
            st=STREAM_RX_HUNT;
        }
    }
    g_stream_rx_time=now;
    if (err) {
        g_stream_rx_state=STREAM_RX_HUNT;
        return;
    }

    switch (st) {
        case STREAM_RX_DATA:
            *g_stream_rx_ptr++=b;
            // no break
        case STREAM_RX_SINK:
            g_stream_rx_crc=crc8_step(g_stream_rx_crc,b);
            if (!--g_stream_rx_cnt) {
                st=STREAM_RX_CRC;
            }
            break;

        case STREAM_RX_HUNT:
            if (STREAM_SYNC==b) {
                st=STREAM_RX_TYPE;
            }
            break;

        case STREAM_RX_TYPE:
            st=_stream_rx_type(b);
            break;

        case STREAM_RX_ARG:
            g_stream_rx_arg=b;
            g_stream_rx_crc=crc8_step(g_stream_rx_crc,b);
            st=STREAM_RX_LEN;
            break;

        case STREAM_RX_LEN: {
            uint8_t type=g_stream_rx_type;
            bool valid;
            if (STREAM_TYPE_DATA==type) {
                valid=(STREAM_CHUNK_SIZE==b);
            } else if (STREAM_TYPE_FINAL==type) {
                valid=(b<=STREAM_CHUNK_SIZE);
            } else {
                valid=(b<=STREAM_CMD_MAX);
            }
            if (!valid) {
                // resume hunting at the byte after SYNC: ARG and LEN once more
                g_stream_discarded++;
                g_stream_diag[STREAM_DIAG_HEADER]++;
                st=STREAM_RX_HUNT;
                if (STREAM_SYNC==g_stream_rx_arg) {
                    st=_stream_rx_type(b);
                } else if (STREAM_SYNC==b) {
                    st=STREAM_RX_TYPE;
                }
                break;
            }
            g_stream_rx_len=b;
            g_stream_rx_cnt=b;
            g_stream_rx_crc=crc8_step(g_stream_rx_crc,b);
            g_stream_rx_store=false;
            if (STREAM_TYPE_CMD==type) {
                if (!g_stream_cmd_pending) {
                    g_stream_rx_ptr=g_stream_cmd_buf;
                    g_stream_rx_store=true;
                }
            } else {
                uint8_t slot=g_stream_rx_arg&STREAM_SLOT_MASK;
                if ((STREAM_SLOT_WAIT==g_stream_slot_state[slot])&&(g_stream_rx_arg==g_stream_slot_seq[slot])) {
                    g_stream_slot_state[slot]=STREAM_SLOT_RX;
                    g_stream_rx_slot=slot;
                    g_stream_rx_ptr=g_stream_buf[slot];
                    g_stream_rx_store=true;
                }
            }
            if (!b) {
                st=STREAM_RX_CRC;
            } else {
                st=g_stream_rx_store ? STREAM_RX_DATA : STREAM_RX_SINK;
            }
            break;
        }

        default:
            // STREAM_RX_CRC
            st=STREAM_RX_HUNT;
            if (g_stream_rx_crc!=b) {
                _stream_rx_abort();
                g_stream_discarded++;
                g_stream_diag[STREAM_DIAG_CRC]++;
                break;
            }
            if (!g_stream_rx_store) {
                break;                      // duplicate or command while busy
            }
            if (STREAM_TYPE_CMD==g_stream_rx_type) {
                g_stream_cmd_code=g_stream_rx_arg;
                g_stream_cmd_len=g_stream_rx_len;
                g_stream_cmd_pending=1;
            } else {
                uint8_t slot=g_stream_rx_slot;
                g_stream_rx_slot=STREAM_SLOT_NONE;
                if (STREAM_SLOT_RX==g_stream_slot_state[slot]) {
                    g_stream_slot_len[slot]=g_stream_rx_len;
                    if (STREAM_TYPE_FINAL==g_stream_rx_type) {
                        g_stream_final_seq=g_stream_rx_arg;
                        g_stream_final=1;
                    }
                    g_stream_slot_state[slot]=STREAM_SLOT_FULL;
                }
            }
            break;
    }
    g_stream_rx_state=st;
}
