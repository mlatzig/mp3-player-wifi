# MP3 board - serial stream protocol (contract)

Status: **v1**. This document is the contract between the **device** (ATmega328P +
STA013 on the MP3 board, firmware in `mp3station/`) and the **host** that supplies
the MP3 data. Hosts:

1. a PC with a USB-UART adapter (CH340) - tool `tools/mp3stream.py`
2. the Pico W board in this repository - it takes over the PC tool's role 1:1.

A change to this document is a change to both sides; bump `PROTO_VERSION`.

## 1. Physical layer

| Item | Value |
|---|---|
| UART | 8N1, no flow-control lines |
| Baud rate | **921 600** (ATmega 14.7456 MHz: U2X = 0, UBRR = 0 – 16× sampling, preferred – or U2X = 1, UBRR = 1; both 0 % error); build option 460 800 as fallback |
| Levels | **3.3 V** (the logic of the whole board runs on 3.3 V; only the DAC has its own 5 V) – the CH340 adapter must be set to 3.3 V |
| Wiring (PC test) | ESP-01 removed; adapter TX → ATmega RXD (PD0, ESP-01 socket pin `TXD`), adapter RX ← ATmega TXD (PD1, socket pin `RXD`), GND |

Throughput at 921 600 Baud: 92 160 byte/s raw, ≈ 88 KB/s payload with 128-byte
chunks – more than 2× the maximum MP3 rate of 320 kbit/s (40 KB/s).

## 2. Frame format

Every message in both directions is one frame:

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | `SYNC` | always `0xA5` |
| 1 | 1 | `TYPE` | message type (ASCII letter, §3) |
| 2 | 1 | `ARG` | sequence number or command code |
| 3 | 1 | `LEN` | payload length 0…255 |
| 4 | `LEN` | `PAYLOAD` | |
| 4+`LEN` | 1 | `CRC` | CRC-8 over `TYPE`, `ARG`, `LEN`, `PAYLOAD` (not `SYNC`) |

**CRC-8:** Dallas/Maxim (CRC-8/MAXIM): polynomial 0x31 reflected (0x8C), init
0x00, no final XOR (table `CRC8_TABLE` in `tools/mp3stream.py`,
`mp3station/src/crc8.cpp`). Check value: CRC of ASCII `123456789` = **0xA1**.

**Receiver rules (both sides):**
- Hunt for `0xA5`. `0xA5` may also occur inside a payload; a wrong start is
  caught by the checks below.
- Unknown `TYPE`, or `LEN` larger than allowed for that type → discard, resume
  hunting at the byte after the discarded `SYNC`.
- Gap of more than **2 ms** between two bytes of one frame → discard.
- `CRC` mismatch → discard silently. Lost data is recovered by the request
  timeout (§4.4), never by a NAK.
- Residual risk: CRC-8 catches every single-bit error, but about 1 in 256
  heavily destroyed frames passes. For a short 3.3 V line this is irrelevant;
  a wrong MP3 chunk causes a short glitch, the STA013 resynchronises on the
  next frame header. (Self test: 2 bad chunks out of 512 at 0.5 % bit errors
  per byte, i.e. ~900 destroyed frames.)

## 3. Message types

### 3.1 Host → device

| `TYPE` | Name | `ARG` | `LEN` / payload |
|---|---|---|---|
| `D` (0x44) | data chunk | sequence number | exactly `N` bytes of MP3 data |
| `F` (0x46) | final chunk | sequence number | 0…`N` bytes, last chunk of the stream |
| `C` (0x43) | command | command code (§3.3) | command arguments |

The host sends `D`/`F` **only** in response to a request `R`; never unsolicited.

### 3.2 Device → host

| `TYPE` | Name | `ARG` | `LEN` / payload |
|---|---|---|---|
| `R` (0x52) | request chunk | sequence number | 0 |
| `A` (0x41) | answer to a command | command code | `[0]` = result (§3.4), then command-specific data |
| `H` (0x48) | hello (sent once after reset) | 0 | same payload as the answer to `I` |
| `E` (0x45) | end of stream – the `F` chunk has been fed completely | sequence number of `F` | 0 |
| `T` (0x54) | text (debug log, optional) | 0 | ASCII, no terminator |

### 3.3 Commands (`C`, code in `ARG`)

| Code | Command | Payload | Answer `A` payload after the result byte |
|---|---|---|---|
| `I` | info | – | `PROTO_VERSION` (= 1), `N` (chunk size), `W` (window), firmware id (ASCII, optional) |
| `P` | play: start a new stream | – | – ; after the answer the device sends `R 0` … `R W-1` |
| `X` | stop: abort the stream, flush the buffer, STA013 stop | – | – |
| `Z` | pause/resume | `[0]` = 1 pause, 0 resume | – |
| `V` | volume | `[0]` = output attenuation in **1 dB** steps, 0 = loudest; the device writes it to the STA013 direct channel attenuation registers DLA (0x46, left→left) and DRA (0x48, right→right); DLB/DRB (mix paths, reset 0xFF = off) and `TONE_ATTEN` are not touched. Takes effect at once, is kept and re-applied on `P` | – |
| `S` | status | – | see below |

Status payload (after the result byte), multi-byte values little-endian:

| Offset | Size | Field |
|---|---|---|
| 1 | 1 | state: 0 idle, 1 buffering, 2 playing, 3 paused, 4 draining (`F` received) |
| 2 | 1 | slots filled (0…`W`) |
| 3 | 2 | underruns since `P` |
| 5 | 2 | discarded frames since reset (CRC errors, rejected headers, unknown `TYPE` after `0xA5`, gaps, UART errors) |
| 7 | 2 | repeated requests since `P` |
| 9 | 1 | STA013 register `ERROR_CODE` (0x0F); `0xFF` = no STA013 answering |
| 10 | 2 | optional diagnosis (device ≥ 1.1d): CRC errors |
| 12 | 2 | headers rejected (unknown `TYPE` after `0xA5`, wrong `LEN`) |
| 14 | 2 | gap > 2 ms inside a frame (detected in the ISR) |
| 16 | 2 | frame watchdog: stuck frame aborted by the main loop |
| 18 | 2 | UART frame errors (FE), also outside frames |
| 20 | 2 | UART overruns (DOR), also outside frames |

Hosts must accept a status payload longer than 10 bytes and may ignore the
extra counters. `ERROR_CODE` values 0x20/0x40/0xC0 seen right after a stream
ended are not documented in the datasheet; they return to 0x00 a little later
(not an error).

### 3.4 Result codes

| Value | Meaning |
|---|---|
| 0 | OK |
| 1 | unknown command |
| 2 | bad argument / wrong length |
| 3 | not possible in this state |
| 4 | STA013 error (e.g. ident ≠ 0xAC) |

### 3.5 Length rules and results (device v1)

- Rejected already at the header (counted as discarded): `D` with `LEN ≠ N`,
  `F` with `LEN > N`, `C` with `LEN > 8`.
- Commands `I`, `P`, `X`, `S` with `LEN ≠ 0` and `Z`, `V` with `LEN ≠ 1`
  (`Z` value > 1) → result 2. `Z` while idle → result 3. `P` while the STA013
  ident is not 0xAC → result 4.
- After reset the device sends `H`, then a `T` line `STA013 ident XX`.

## 4. Stream transfer

### 4.1 Chunks and sequence numbers

- After `P` the stream is cut into chunks of `N` bytes; chunk *k* carries
  stream bytes `[k·N, k·N + N)`. Its sequence number is `k mod 256`.
- The last chunk is sent as `F` with 0…`N` bytes (also when the stream length is
  a multiple of `N`: then the last full chunk is `F` with `LEN = N`; an empty
  stream is a single `F` with `LEN = 0`).
- `N` (≤ 255) and `W` are chosen by the device and announced in `I`/`H`.
  Recommendation for the ATmega328P: **`N` = 128, `W` = 8** (1 KB buffer).
- `W` is a power of two, 2…64. The device stores chunk *k* in slot
  `k mod W`; therefore at most `W` chunks are requested or held at a time.

### 4.2 Device behaviour

1. On `P`: stop any running stream, empty all slots, sequence counter = 0,
   answer `A P 0`, then send `R 0` … `R W-1`.
2. On a valid `D`/`F` for a requested sequence number whose slot is empty:
   store it, mark the slot filled. Anything else (duplicate, not requested) is
   dropped silently.
3. **Prebuffer:** start feeding the STA013 when all `W` slots are filled or `F`
   has been received.
4. Feed the slots in sequence order while STA013 `DATA_REQ` is active. When a
   slot is empty: count it as **one underrun** (per gap, not per byte), wait;
   continue as soon as it is filled (no new prebuffering).
5. As soon as a slot is consumed completely, request the chunk `W` positions
   ahead: `R (s + W) mod 256` – unless `F` has already been received at or before
   that position.
6. After the last byte of `F` has been fed: send `E`, state idle. The STA013 stays in RUN/PLAY so that its internal buffer plays out; `X` switches it off.
7. `X`: like the end of a stream without `E`; `Z 1`: stop feeding (STA013 PLAY = 0),
   keep the buffer; `Z 0`: continue.

### 4.3 Host behaviour

The host keeps the index `next` of the next new chunk (0 after `P`) and the last
`W` chunks it sent (or their offsets). On `R s`:

- `s` is `next` or up to `W-1` positions ahead of it (`(s − next) mod 256 < W`)
  and the stream is not finished → send the chunks `next` … `s` in order
  (`D`, or `F` for the last one), `next` = position after `s`. A request ahead
  of `next` means earlier requests were destroyed on the line; the device
  requests in order, so all chunks up to `s` are wanted.
- `s` is one of the last `W` chunks sent → **send this chunk again** (same type,
  same data)
- otherwise → ignore

The host does not need timers for the transfer; every repetition is driven by
the device.

### 4.4 Timeouts and repetition (device)

- Every requested but not yet received sequence number is requested again with
  `R` when its last request is older than **`T_RETRY` = 30 ms**. Simplification
  allowed: every `T_RETRY`, repeat `R` for all missing sequence numbers.
- This covers all errors: a destroyed `D`/`F` (CRC), a destroyed `R` and lost
  bytes. Duplicates are harmless on both sides (§4.2/2, §4.3).

### 4.5 Buffer and latency

With `N` = 128, `W` = 8 the buffer holds 1 KB = 64 ms at 128 kbit/s
(25 ms at 320 kbit/s). Transferring one chunk takes 1.44 ms at 921 600 Baud.
The host's response time (request → first data byte) must stay clearly below
the buffer time; a PC with a CH340 usually achieves a few ms, the Pico host
later < 1 ms. Bit rates of 64…192 kbit/s are recommended for the PC test.

## 5. Notes for the implementations

- **Device timing:** at 921 600 Baud one byte arrives every 10.85 µs
  (160 clock cycles at 14.7456 MHz); the ATmega has only a 2-byte receive
  FIFO. Receive by USART RX interrupt with a small state machine that writes the
  payload directly into the slot; compute the CRC in the ISR with the table
  (~10 cycles) or afterwards in the main loop. Feed the STA013 via SPI from the
  main loop (SPI at F_CPU/2); I²C accesses (volume) must not block interrupts.
- **Device v1 resynchronisation:** after a CRC error the device does not search
  the discarded payload for another `0xA5` (no buffer for it); a frame that
  starts inside a destroyed frame is lost too and is recovered by `T_RETRY`.
  Rejected headers are re-scanned from the byte after `SYNC` as required in §2.
- **STA013 clock:** the init table ends with the PLL values for a 14.7456 MHz
  crystal from datasheet table 10 (PCMDIVIDER 1, PCMCONF 33, PLLCTL 7/6 = 0/12,
  0x0B = 3, MFSDF_441 16, PLLFRAC_441 0/4, MFSDF 15, PLLFRAC 85/85, PLLCTL 5 =
  161, DATA_REQ_ENABLE 4) – identical to the PJRC MP3 player
  (pjrc.com/tech/mp3/sta013.html). The patch part is ST's `p02_0609.bin`, the
  last version published for this (discontinued) chip. One PLL setting covers
  all MPEG-1/2/2.5 sample rates (datasheet 5.5); the board test confirms it.
- **Host:** strips a leading ID3v2 tag before sending (the STA013 would try to
  decode embedded pictures). ID3v1 at the end is harmless.
- **Reference implementation:** `tools/mp3stream.py` implements the host and a
  device simulator (`selftest`) with error injection; it is the executable form
  of §4.

## 6. STA013 input buffer

ST does not state the size of the STA013 input buffer in the datasheet (the
5-byte buffer there is the *ancillary data* buffer, registers 0x59–0x5D). What
is known from measurements:

- **PJRC** (https://www.pjrc.com/mp3/sta013.html): oscilloscope captures show
  that the chip accepts at least **206 bytes** after `DATA_REQ` is asserted; one
  burst of ~1725 bits went in within 345 µs. PJRC also notes that it is safe to
  send at least one byte (8 bits) while `DATA_REQ` is active.
- **CompuPhase** (https://www.compuphase.com/mp3/sta013.htm): `DATA_REQ` stays
  high until a **complete MP3 frame** has been loaded; the pulses come at the
  frame interval (26.1 ms at 44.1 kHz, 24 ms at 48 kHz). An STMicroelectronics
  engineer confirmed by e-mail a **dual buffer**: a back buffer holding the
  complete frame being decoded and a front buffer prefetching the next frame.
  Frame size (MPEG-1 Layer III) = 144 × bitrate / sample rate, i.e. 418 bytes at
  128 kbit/s and **1045 bytes at 320 kbit/s / 44.1 kHz** – so the chip holds at
  least one full frame (> 1 KiB) plus the prefetch.
- Non-MP3 data (e.g. a large ID3 tag) is skipped and `DATA_REQ` stays high until
  a valid frame has arrived.

Consequence for this protocol (confirmed by a board test): the
device's underrun counter counts moments with an empty slot while `DATA_REQ` is
active; as long as the next frame is complete before the current one has been
played (≈ 26 ms at 44.1 kHz), nothing is audible. Recording of the line output
showed no dropout up to 320 kbit/s CBR and VBR V0 (gaps ≥ 5 ms would have been
detected), although the device counted up to ~2 500 underruns at 320 kbit/s.
