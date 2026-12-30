# The MP3 board (mp3station-1)

This folder holds the EAGLE design files of the MP3 board: an ATmega328P, an STA013 MP3 decoder and a CS4334 stereo
DAC with a line output, designed by the author in 2016 for an ESP-01 WiFi module in a socket on the board. In
MP3-Player-WiFi the ESP-01 is left out and the Pico board connects to its socket. The circuit, pins and connectors are
described in [docs/mp3-board/hardware.md](../../docs/mp3-board/hardware.md).

| File | Content |
|---|---|
| [`mp3station-1.sch`](mp3station-1.sch) | schematic (EAGLE 6.5.0, XML) |
| [`mp3station-1.brd`](mp3station-1.brd) | board layout (EAGLE 6.5.0, XML), 87.9 mm x 69.9 mm, two layers |
| [`mp3station-1.pdf`](mp3station-1.pdf) | schematic as PDF (exported from EAGLE) |

The files should open in EAGLE 6.5 or later and in tools that import EAGLE XML files (for example KiCad). All
libraries are embedded in the files. There are no Gerber files.

## Parts

Generated from the schematic (part names, values, packages and library devices as drawn), with notes added.
Through-hole parts except the STA013, the CS4334, the regulator and the mini-USB socket (SMD).

| Part | Value | Package | Library / device | Note |
|---|---|---|---|---|
| C1, C2, C10, C11 | 22p | C025-024X044 | rcl / C-EU025-024X044 | crystals Q1 (ATmega) and Q2 (STA013), NP0/C0G |
| C3, C4, C5, C8, C9, C12, C14, C16, C17, C18 | 100n | C025-024X044 | rcl / C-EU025-024X044 | decoupling; C4 at AREF, C9 at the STA013 PLL supply |
| C6, C21 | 1u | E2,5-5 | rcl / CPOL-EUE2.5-5 | electrolytic: C6 regulator input, C21 CS4334 supply |
| C7 | 1000u | E5-10,5 | rcl / CPOL-EUE5-10.5 | electrolytic, 3.3 V output |
| C13 | 470p | C025-024X044 | rcl / C-EU025-024X044 | STA013 PLL filter |
| C15 | 4.7n | C025-024X044 | rcl / C-EU025-024X044 | STA013 PLL filter (with R6) |
| C19, C20 | 3u3 | E2,5-5 | rcl / CPOL-EUE2.5-5 | electrolytic, audio coupling (+ towards the CS4334) |
| C22, C23 | 3n3 | C025-024X044 | rcl / C-EU025-024X044 | audio output filter |
| IC1 | ATMEGA328 | DIL28-3 | avr-7 / MEGA48/88/168-PU | ATmega328P-PU (drawn with the MEGA48/88/168 device, same pinout) |
| IC2 | 3V3 | SOT223 | v-reg / LD117A?*S | LD1117S33 |
| IC3 | - | SO28W | st013 / STA013S | STA013 (SO-28) |
| IC4 | - | SO-8 | cs4334 / CS4334 | CS4334 (SO-8) |
| IC5 | - | ESP01 | esp8266modules / ESP01 | 2 x 4 socket for an ESP-01; **leave the module out**, the Pico board connects here |
| J1 | ISP | ML6L | con-harting-ml / ML6L | 6-pin ISP (pin 2 VTG not connected) |
| JP1 | FUSE | 19560 | fuse / 19560 | fuse holder or jumper: 5 V from X1 |
| JP2 | I2C | 1X04 | pinhead / PINHD-1X4 | optional |
| JP3 | 5V | 1X02 | pinhead / PINHD-1X2 | 5 V input |
| JP4 | SPI | 1X06 | pinhead / PINHD-1X6 | optional |
| JP5 | 3.3V | 1X02 | pinhead / PINHD-1X2 | optional, measuring point |
| JP6 | IO | 1X05 | pinhead / PINHD-1X5 | optional (PD5-PD7) |
| JP7 | CON | 1X08 | pinhead / PINHD-1X8 | optional (PC0-PC5) |
| L1 | 100u/470u | 6000-XXXX-RC | rcl / L-EU6000-XXX-RC | choke 100-470 µH, CS4334 supply |
| LOUT | L | 2,54/0,8 | wirepad / 2,54/0,8 | wire pad, left output |
| Q1, Q2 | 14.7456M | QS | special / XTAL/S | 14.7456 MHz crystals (HC-49/S) |
| R1, R7, R12, R13 | 10k | 0207/10 | rcl / R-EU_0207/10 | R1 /RESET pull-up, R7 ESP-01 CH_PD, R12/R13 audio |
| R2, R3 | 4,7k | 0207/10 | rcl / R-EU_0207/10 | 4.7 kΩ, I2C pull-ups |
| R4, R5 | 4,7 | 0207/10 | rcl / R-EU_0207/10 | 4.7 Ω, STA013 PLL supply (PVDD/PVSS) |
| R6 | 1k | 0207/10 | rcl / R-EU_0207/10 | STA013 PLL filter |
| R8, R10 | 270k | 0207/10 | rcl / R-EU_0207/10 | load of the DAC outputs |
| R9, R11 | 0 | 0207/10 | rcl / R-EU_0207/10 | wire bridges |
| R14, R15 | 560 | 0207/10 | rcl / R-EU_0207/10 | audio output series resistors |
| ROUT | R | 2,54/0,8 | wirepad / 2,54/0,8 | wire pad, right output |
| X1 | - | 32005-201 | con-cypressindustries / MINI-USB-32005-201 | mini-USB, 5 V only |
| XL, XR | - | TOBU3 | con-hirschmann / TOBU3 | cinch sockets, line out left/right |

Not in the list: the ESP-01 module itself (not needed).

## Build notes

1. **Power first:** IC2, C6, C7, JP1 or JP3: check 3.3 V (JP5) before the ICs go in.
2. **SMD parts:** the STA013 (SO-28, 1.27 mm pitch) and the CS4334 (SO-8); then the through-hole parts.
3. **Program the ATmega** through J1 with a **3.3 V** programmer, the board powered by its own 5 V: fuses, then the
   firmware ([docs/mp3-board/building.md](../../docs/mp3-board/building.md)). MOSI and SCK also reach the STA013,
   which is a 3.3 V part.
4. **Test** with a PC and a 3.3 V USB-serial adapter in the ESP-01 socket (`tools/mp3stream.py info`, then `play`).
5. Connect the Pico board (four wires: TX, RX, 5 V, GND; see [the Pico board's cable table](../../docs/pico-board/hardware.md#cable-to-the-mp3-board)).

## Schematic and assembled board

- The ATmega is drawn with the device MEGA48/88/168-PU and the value ATMEGA328; the board carries an ATmega328P-PU.
- The STA013's I2C lines are on **PB0/PB1** (bit-banged), not on the ATmega's hardware I2C pins PC4/PC5.
- The silkscreen reads "(C) 2016 Mario Latzig".

## Licence

The design files in this folder are licensed under the MIT licence, like the rest of MP3-Player-WiFi (see
[`LICENSE`](../../LICENSE) and [`THIRD_PARTY_NOTICES.md`](../../THIRD_PARTY_NOTICES.md)).

Most embedded parts come from the standard libraries of CadSoft EAGLE 6.5 (`avr-7`, `rcl`, `special`, `pinhead`,
`v-reg`, `st013`, `fuse`, `wirepad`, `con-harting-ml`, `con-hirschmann`, `con-cypressindustries`, `supply1`,
`supply2`). The libraries `esp8266modules` (IC5) and `cs4334` (IC4) carry no description and no licence statement;
their origin is not recorded, and they are not covered by the MIT licence of this design. If you are an author of one
of them, please open an issue in this repository.
