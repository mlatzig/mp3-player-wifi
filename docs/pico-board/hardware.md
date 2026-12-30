# Pico board - hardware

The Pico board is a Raspberry Pi Pico W with two SPI memory chips and an optional USB-serial converter. The author
built it on his DevBoard V2; its EAGLE files, solder bridges, parts list and build order are in
[hardware/devboard-v2/](../../hardware/devboard-v2/README.md). This page describes what the firmware needs, so you can
also build it on a breadboard or your own board.

Contents:

- [Parts](#parts)
- [Pins](#pins)
- [Memory chips](#memory-chips)
- [Console (CH340)](#console-ch340)
- [Cable to the MP3 board](#cable-to-the-mp3-board)
- [Power](#power)

## Parts

| Part | Value | Note |
|---|---|---|
| Raspberry Pi Pico W | RP2040 + CYW43439 | required; the firmware is built for `pico_w` only (a Pico 2 W is not supported) |
| SPI-NAND | W25N02KVZEIE, 2 Gbit (256 MB), 3.3 V | required; WSON-8 (8 x 6 mm); 100 nF at the chip, 10 kΩ pull-up on /CS |
| SPI-FRAM | FM25V01, 128 kbit (16 KB) | recommended; SOIC-8; 100 nF, 10 kΩ pull-up on /CS. Without it the firmware runs, but forgets the positions and group settings at power-off |
| 2 x 10 kΩ | pull-ups | /WP and /HOLD of both chips to 3.3 V |
| CH340 USB-serial converter (or any 3.3 V adapter) | | optional: console; the Pico W's own USB works as console too |
| OLED module 2.42" 128 x 64, SSD1309, 7 pins (GND, VCC, SCL, SDA, RES, DC, CS) | 3.3 V | optional, in SPI mode (as delivered); see [Display](#display-optional) |
| MP3 board | | see [Part 2](../mp3-board/hardware.md) |
| 5 V supply | | see [Power](#power) |

## Pins

| GPIO | Function | Connection |
|---|---|---|
| GP8 | UART1 TX -> MP3 board (ATmega RXD) | cable, see below |
| GP9 | UART1 RX <- MP3 board (ATmega TXD) | cable, see below |
| GP10 | SPI1 SCK -> display (optional) | display SCL |
| GP11 | SPI1 TX (MOSI) -> display | display SDA |
| GP12 | CS display (software chip select) | display CS |
| GP13 | UART0 RX <- console (USB-serial TX) | CH340 TXD |
| GP14 | D/C display (data/command) | display DC |
| GP15 | reset display | display RES |
| GP18 | SPI0 SCK | NAND and FRAM pin 6 |
| GP19 | SPI0 TX (MOSI) | NAND and FRAM pin 5 (SI) |
| GP20 | SPI0 RX (MISO) | NAND and FRAM pin 2 (SO) |
| GP26 | CS NAND (software chip select) | NAND pin 1, 10 kΩ pull-up |
| GP27 | CS FRAM (software chip select) | FRAM pin 1, 10 kΩ pull-up |
| GP28 | UART0 TX -> console (USB-serial RX) | CH340 RXD |
| GP23, GP24, GP25, GP29 | used inside the Pico W module (wireless chip) | - |
| all others | free | - |

The LED of the Pico W is on the wireless chip; the firmware drives it (see [using.md](using.md#led)).

## Memory chips

Both chips share SPI0 and differ only in the chip select. Both have the same pin order (SO-8 style: 1 /CS, 2 SO,
3 /WP, 4 GND, 5 SI, 6 SCK, 7 /HOLD, 8 VCC), so they fit the same footprint.

- The firmware uses **1-bit SPI** only. Tie /WP and /HOLD to 3.3 V (10 kΩ each, or directly); they need no GPIO.
- **NAND:** SPI clock 31.25 MHz (62.5 MHz failed in tests; 31.25 MHz reads about 2.8 MB/s and writes about
  2.3 MB/s). The chip must be the 3.3 V type W25N02KV**ZEIE**. The firmware uses blocks 0-1 for the directory, blocks
  2-2046 for files and block 2047 for the bench test (console key `b`).
- **FRAM:** the same 31.25 MHz (the FM25V01 allows 40 MHz). It holds two alternating copies of the position store
  (0x0000 and 0x0100); 0x3F00-0x3FFF is the test area of console key `f`.
- Without a NAND the firmware starts and reports `nand none`; a new or foreign NAND shows `nand no-fs` and must be
  formatted once (console key `F` twice, or see [using.md](using.md#first-start)).

## Console (CH340)

The firmware prints status lines and accepts setup commands on **UART0 at 115200 baud 8N1** (GP28 TX, GP13 RX) and,
at the same time, on the Pico W's own USB (USB-CDC). A USB-serial converter on UART0 is handy because its port stays
when the Pico resets; it must use **3.3 V** levels. On the DevBoard V2 it is the on-board CH340G at the USB-B socket.

## Cable to the MP3 board

Four wires (see the photo in the [README](../../README.md)). The MP3 board has a socket for an ESP-01 WiFi module;
leave the ESP-01 out, the two data wires go into its socket. The MP3 board takes its 5 V from the Pico board:

| Pico board | MP3 board | Signal |
|---|---|---|
| GP8 (UART1 TX) | ESP-01 socket pin `TXD` | -> ATmega RXD (PD0) |
| GP9 (UART1 RX) | ESP-01 socket pin `RXD` | <- ATmega TXD (PD1) |
| `+` of the buzzer footprint (net VCC, the board's 5 V; the buzzer is not fitted) | JP3 pin 1 (VCC) | 5 V |
| JP9 pin 3 (GND) | JP3 pin 2 (GND) | GND |

The socket pins are named from the ESP-01's point of view, so the Pico's TX goes to the pin `TXD`. Both boards run
on 3.3 V logic: no level shifter. Never connect the two 3.3 V rails; each board has its own regulator. If the MP3
board has its own 5 V (mini-USB X1), leave the 5 V wire out and keep GND. The serial line runs at 921600 baud (the Pico's divider gives 920810 baud, -0.08 %); keep the cable short (a few Dupont
wires are fine).

## Display (optional)

A 2.42" OLED module with the SSD1309 controller (128 x 64, sold in white, blue, green or yellow) on its own SPI bus
(SPI1), apart from the memory chips. Use it in SPI mode, as these modules are usually delivered (resistors R3/R4/R5
on the module select SPI or I2C). Seven wires:

| Display pin | Pico board | DevBoard V2 header |
|---|---|---|
| GND | GND | JP5 |
| VCC | 3.3 V (not 5 V) | JP5 |
| SCL | GP10 | JP2.3 |
| SDA | GP11 | JP2.4 |
| CS | GP12 | JP2.5 |
| DC | GP14 | JP2.7 |
| RES | GP15 | JP2.8 |

The firmware only writes to the display; without one it runs the same. OLED panels burn in when they show the
same picture for a long time, so the firmware switches the panel off a minute after the last operation (see
[using.md](using.md#display)).

## Power

The Pico W runs from 3.3 V or 5 V like any Pico. On the DevBoard V2 the module's own regulator is switched off
(3V3_EN tied to GND) and the board's LD1117 feeds 3.3 V into 3V3(OUT); there the Pico W **does not start from its
own USB cable alone** - the board needs its 5 V (USB-B socket or the 5 V header). When you flash by BOOTSEL on that
board, connect both: board 5 V and the USB cable to the Pico W.

On a breadboard with a plain Pico W, its USB socket (or 5 V into VSYS) powers everything; the two memory chips and the
CH340 draw only a few mA.
