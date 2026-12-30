# The author's board: DevBoard V2 (dev-pi-pico-02)

This folder holds the EAGLE design files of **DevBoard V2** (`dev-pi-pico-02`), the author's development board for the
Raspberry Pi Pico family. The Pico board of MP3-Player-WiFi is a DevBoard V2 with a **Pico W**. The board is a generic
dev board: a socket for the Pico, a fixed VGA output (resistor DAC, HD-15 socket), a CH340 USB-serial converter, its
own 3.3 V regulator, two SO-8 places for SPI memory chips, pull-up resistors, pin headers for most GPIOs and a few
extras (buzzer driver, I2C header, W5500 module, 4050 level shifter). Solder bridges between test pads and the GPIO
headers connect the parts to the GPIOs. The same board, with a Pico 2, carries
[RP2AT-VGA](https://github.com/mlatzig/rp2at-vga).

| File | Content |
|---|---|
| [`dev-pi-pico-02.sch`](dev-pi-pico-02.sch) | schematic (EAGLE 6.5.0, XML) |
| [`dev-pi-pico-02.brd`](dev-pi-pico-02.brd) | board layout (EAGLE 6.5.0, XML), 85.07 mm x 76.5 mm |
| [`dev-pi-pico-02.pdf`](dev-pi-pico-02.pdf) | schematic as PDF (exported from EAGLE 6.5) |

The files should open in EAGLE 6.5 or later and in tools that import EAGLE XML files (for example KiCad). All
libraries are embedded in the files; you need no extra library. There are no Gerber files.

## Contents

- [What MP3-Player-WiFi uses](#what-mp3-player-wifi-uses)
- [Solder bridges and wires](#solder-bridges-and-wires)
- [GPIO assignment](#gpio-assignment)
- [Parts](#parts)
- [Build order](#build-order)
- [Schematic and assembled board](#schematic-and-assembled-board)
- [Licence](#licence)

## What MP3-Player-WiFi uses

| Function | On the board | Needed for |
|---|---|---|
| Pico W U1 | Pico socket (RP2040 + CYW43439 WiFi) | everything |
| Power | IC1 LD1117 3.3 V into the Pico's 3V3(OUT); 5 V from X1 (via JP3) or JP4 | supply |
| SPI-NAND U$2 (W25N02KVZEIE, 256 MB) | SO-8 place U$2 on the shared memory bus, CS = TP3 | MP3 files |
| SPI-FRAM U$1 (FM25V01, 16 KB) | SO-8 place U$1 on the same bus, CS = TP8 | positions, volume, groups |
| CH340 U$4 (+ X1 USB-B) | USB-serial converter, TP1/TP2 | console, 115200 baud |
| GP8/GP9 on header JP2, 5 V and GND | four wires to the MP3 board | the MP3 stream (921600 baud) and the MP3 board's 5 V |
| GP10-GP12, GP14, GP15 on header JP2 | optional OLED display (SPI1) | see [the Pico board's hardware page](../../docs/pico-board/hardware.md#display-optional) |

Not used (leave unassembled): the VGA output (X2, R1-R6, R11, R12 - they would hang on GP0-GP5, GP8 and GP9), the
Mini-W5500 module U$5, the 4050 level shifter IC2 with the headers JP13/JP14, the SENSOR header JP9 with R7 (only pin 3 = GND is used, for the MP3 board cable), the I2C
header JP10 with its pull-ups, the buzzer with U$3 and R16 (only its `+` pad is used: 5 V for the MP3 board), and the VBUS diode (PAD1-PAD2; see below). No PSRAM.

## Solder bridges and wires

Every test pad TP1-TP9 sits exactly 2.54 mm to the side of a pin of the GPIO headers JP2/JP7. A **solder bridge**
(or a short wire) between the test pad and the header pin connects the part to the GPIO; without it the GPIO stays
free.

| Bridge | Net | Part | Header pin | GPIO | Function | Pull-up |
|---|---|---|---|---|---|---|
| TP1 | UTXD | U$4 TXD (CH340 sends) | JP2.6 | GP13 | UART0 RX | - |
| TP2 | URXD | U$4 RXD (CH340 receives) | JP7.1 | GP28 | UART0 TX | - |
| TP3 | LCS2 | U$2 /CS (NAND) | JP7.3 | GP26 | CS NAND (software) | R15 10 kΩ |
| TP4 | LRST | U$1/U$2 /WP (pin 3) | JP7.5 | GP21 | **leave open** | R14 10 kΩ |
| TP5 | LMISO | U$1/U$2 SO (pin 2) | JP7.6 | GP20 | SPI0 RX (MISO) | - |
| TP6 | LMOSI | U$1/U$2 SI (pin 5) | JP7.7 | GP19 | SPI0 TX (MOSI) | - |
| TP7 | LSCK | U$1/U$2 SCK (pin 6) | JP7.8 | GP18 | SPI0 SCK | - |
| TP8 | LCS | U$1 /CS (FRAM) | JP7.2 | GP27 | CS FRAM (software) | R9 10 kΩ |
| TP9 | LINT | U$1/U$2 /HOLD (pin 7) | JP7.4 | GP22 | **leave open** | R8 10 kΩ |

- The firmware drives both chips in **1-bit SPI**. /WP and /HOLD are held high by R14/R8; TP4 and TP9 stay open, so
  GP21 and GP22 remain free.
- U$1 and U$2 share all bus lines; only the chip selects differ (LCS -> U$1, LCS2 -> U$2). The Mini-W5500 U$5 would
  also sit on LCS and the bus - do not fit it.
- The FM25V01 has the same pin order as the NAND (/CS, SO, /WP, VSS, SI, SCK, /HOLD, VDD) and fits the same place.

Wires (no test pad):

| Connection | From | To | Note |
|---|---|---|---|
| UART1 TX | JP2.1 (GP8) | MP3 board, ESP-01 socket pin `TXD` (ATmega RXD) | Dupont wire |
| UART1 RX | JP2.2 (GP9) | MP3 board, ESP-01 socket pin `RXD` (ATmega TXD) | Dupont wire |
| 5 V | `+` pad of the buzzer footprint (net VCC, the board's 5 V; buzzer not fitted) | MP3 board JP3 pin 1 (VCC) | Dupont wire |
| GND | JP9 pin 3 (GND) | MP3 board JP3 pin 2 (GND) | Dupont wire |

Both boards use 3.3 V logic; the MP3 board takes its 5 V from this board (with its own 5 V on its mini-USB socket
X1, leave the 5 V wire out and keep GND).

**VBUS diode not needed:** with RP2AT-VGA the board feeds the Pico's own USB socket (USB host) through a diode from
VCC to VBUS (PAD1-PAD2). Here the Pico's USB is only a device (BOOTSEL, USB-CDC console) and the module's regulator is
off, so the diode is left out; then there is no connection between the board's 5 V and the PC's VBUS. Fitting it
anyway works as long as the board's 5 V is not clearly higher than the PC's.

## GPIO assignment

| GPIO | Function | Connection |
|---|---|---|
| GP8 | UART1 TX -> MP3 board | wire JP2.1 |
| GP9 | UART1 RX <- MP3 board | wire JP2.2 |
| GP10-GP12 | display SPI1 SCK, MOSI, CS (optional) | wires JP2.3-JP2.5 |
| GP13 | UART0 RX <- CH340 | TP1 |
| GP14, GP15 | display DC, RES (optional) | wires JP2.7, JP2.8 |
| GP18-GP20 | SPI0: SCK, MOSI, MISO | TP7, TP6, TP5 |
| GP23, GP24, GP25, GP29 | used inside the Pico W (CYW43439) | - |
| GP26 | CS NAND (U$2) | TP3 |
| GP27 | CS FRAM (U$1) | TP8 |
| GP28 | UART0 TX -> CH340 | TP2 |
| all others | free | - |

## Parts

Only the parts MP3-Player-WiFi needs.

| Part | Value | Note |
|---|---|---|
| C1 | 1 µF electrolytic | input of IC1, mind the polarity |
| C2 | 1000 µF electrolytic | 3.3 V output, mind the polarity |
| C3 | 100 nF | decoupling 3.3 V at IC1 |
| C4 | 100 nF (1206) | decoupling of U$1 (FRAM) |
| C5 | 100 nF (1206) | decoupling of U$2 (NAND) |
| C6, C7 | 22 pF | crystal of the CH340G, NP0/C0G |
| C8 | 100 nF | CH340G (V3 and VCC on 3.3 V: 3.3 V operation) |
| IC1 | LD1117S33 (SOT-223) | 3.3 V for the Pico W (module regulator off: 3V3_EN to GND) |
| JP2, JP7 | pin or socket headers (GPIO) | for the bridges and the cable |
| JP3 | jumper "FUSE" | 5 V from X1 to the board (no fuse on the board) |
| JP4 | pin header 5V | external 5 V (optional once X1 is fitted) |
| JP5 | pin header 3.3V | measuring point (optional) |
| JP6 | pin header RESET | RUN to GND (optional) |
| JP11 | pin header USB | CH340 TX/RX, measuring point (optional) |
| Q1 | 12 MHz crystal (HC-49/S) | CH340G |
| R8 | 10 kΩ (1206) | pull-up LINT = /HOLD |
| R9 | 10 kΩ (1206) | pull-up LCS (FRAM off at start) |
| R14 | 10 kΩ (1206) | pull-up LRST = /WP |
| R15 | 10 kΩ (1206) | pull-up LCS2 (NAND off at start) |
| TP1-TP3, TP5-TP8 | solder bridges | table above |
| U$1 | FM25V01 (SPI-FRAM 128 kbit, SOIC-8) | on the SO08WIDE pads |
| U$2 | W25N02KVZEIE (SPI-NAND 2 Gbit, WSON-8 8 x 6 mm) | 3.3 V type; on the SO08WIDE pads |
| U$4 | CH340G (SOIC-16) | 3.3 V operation |
| U1 | Raspberry Pi Pico W | in the Pico footprint |
| X1 | USB-B | 5 V and the CH340 |

**Not fitted:** C9, IC2, JP1, JP8-JP10, JP12-JP14, PAD1-PAD2 diode and bridge, R1-R7, R10-R13, R16, U$3, U$5, X2,
BUZZER.

## Build order

1. **Power:** IC1, C1-C3, JP4 (and JP5/JP6) without the Pico: 5 V on JP4, measure 3.25-3.35 V at JP5.
2. **Pico W:** insert it; flash `mp3pw.uf2` by BOOTSEL (board 5 V **and** the Pico's USB cable), the LED blinks once
   the WiFi is set up; the console appears on the Pico's USB.
3. **CH340G:** U$4, Q1, C6-C8, X1, JP3, bridges **TP1, TP2**: the console appears on the CH340's serial port; from now
   on X1 powers the board.
4. **NAND:** U$2, C5, R8, R14, R15, bridges **TP3, TP5, TP6, TP7**: console key `n` shows the JEDEC ID, `b` runs the
   bench, `F F` formats.
5. **FRAM:** U$1, C4, R9, bridge **TP8**: key `f` shows the ID and runs a short test.
6. **Cable** to the MP3 board: GP8, GP9, GND.

## Schematic and assembled board

- U$1/U$2 are drawn with the device name AT25FS010 (a SparkFun footprint for SO-8 memory chips); the chips are an
  FM25V01 and a W25N02KV. Only the footprint matters.
- The bridges TP1-TP8 and the cable are not part of the layout.
- The **SWD header JP8** goes to the pad positions of a Pico 1; with the Pico W it is untested. The author flashes by
  USB (BOOTSEL/picotool) only.
- The silkscreen reads "(C) 2026 M. Latzig Dev Pi Pico V2.0".

## Licence

The design files in this folder are licensed under the MIT licence, like the rest of MP3-Player-WiFi (see
[`LICENSE`](../../LICENSE)).

Exception: the parts U$1 and U$2 come from the **SparkFun-DigitalIC** library of SparkFun Electronics, which is
licensed under the Creative Commons Attribution-ShareAlike 4.0 International licence (CC BY-SA 4.0,
<https://creativecommons.org/licenses/by-sa/4.0/>). These embedded library parts stay under CC BY-SA 4.0; the library
description with this notice is kept in both files.

The VGA socket X2 (package HDF15H, device F15) comes from the Adafruit EAGLE library (Adafruit Industries,
<https://github.com/adafruit/Adafruit-Eagle-Library>), which its authors released into the public domain.

The embedded libraries `RpiPico` (U1, most likely from <https://github.com/Lobo-T/RPI-Pico-Eagle-lib>),
`ethernet-mikroavr` (U$5, not fitted, from <https://github.com/jimmisitepu88/library-eagle-mikroavr>) and `ch340g`
(U$4, origin unknown) carry no licence statement, neither in the files nor in their sources, and are not covered by
the MIT licence of this design. If you are an author of one of them, please open an issue in this repository.

The other embedded parts come from the standard libraries of CadSoft EAGLE 6.5 (`rcl`, `pinhead`, `v-reg`, `40xx`,
`crystal`, `buzzer`, `wirepad`, `testpad`, `supply1`, `supply2`) and from the author's own library `BaseApp`.
