# MP3 board - hardware

The MP3 board decodes the stream: an ATmega328P receives MP3 data over its UART and feeds an STA013 MP3 decoder, whose
I2S output drives a CS4334 stereo DAC with a line output on two cinch sockets. The author designed it in 2016 for an
ESP-01 WiFi module in a socket on the board; in this project the ESP-01 is left out and the Pico board's cable goes
into that socket. EAGLE files and the full parts list: [hardware/mp3station/](../../hardware/mp3station/README.md).

Contents:

- [Block diagram](#block-diagram)
- [Main parts](#main-parts)
- [ATmega328P pins](#atmega328p-pins)
- [Power](#power)
- [Audio output](#audio-output)
- [Connectors](#connectors)
- [Connection to the Pico board](#connection-to-the-pico-board)

## Block diagram

```
 ESP-01 socket          ATmega328P              STA013                 CS4334
 (Pico GP8/GP9) --UART--> PD0/PD1    --SPI data--> SDI/SCKR   --I2S-->  SDATA/SCLK/LRCK/MCLK --> L/R line out
                          PB0/PB1    --I2C------>  SCL/SDA
                          PD3        --reset---->  /RESET
                          PD4        <--DATA_REQ-- OUT/DATA
                          14.7456 MHz            14.7456 MHz
```

## Main parts

| Part | Value | Function |
|---|---|---|
| IC1 | ATmega328P (DIP-28) | stream protocol, STA013 control; 14.7456 MHz crystal Q1 |
| IC3 | STA013 (SO-28) | MPEG 1/2/2.5 Layer III decoder with its own 14.7456 MHz crystal Q2 and PLL filter (R6, C13, C15) |
| IC4 | CS4334 (SO-8) | 24-bit stereo DAC, 5 V |
| IC2 | LD1117 3.3 V (SOT-223) | 3.3 V for the ATmega, the STA013 and the ESP-01 socket |
| IC5 | ESP-01 socket (2 x 4) | **leave the ESP-01 out**; the Pico board connects here |

## ATmega328P pins

From [`mp3station/include/pindef.h`](../../mp3station/include/pindef.h) and the schematic:

| Pin | Function | Connection |
|---|---|---|
| PB0 | I2C SCL (bit-banged) | STA013 SCL, 4.7 kΩ pull-up R2, header JP2 |
| PB1 | I2C SDA (bit-banged) | STA013 SDA, 4.7 kΩ pull-up R3, header JP2 |
| PB2 | STA013 BIT_EN (serial input enable) | header JP4 "CS" |
| PB3 | SPI MOSI -> STA013 SDI (MP3 data) | ISP J1, header JP4 |
| PB4 | SPI MISO | ISP J1, header JP4 (the STA013 has no data output here) |
| PB5 | SPI SCK -> STA013 SCKR | ISP J1, header JP4 |
| PB6, PB7 | crystal Q1 14.7456 MHz (22 pF C1, C2) | - |
| PC0-PC5 | free | header JP7 "CON" |
| PC6 | /RESET, 10 kΩ pull-up R1 | ISP J1 |
| PD0 (RXD) | UART RX <- host | ESP-01 socket pin `TXD` |
| PD1 (TXD) | UART TX -> host | ESP-01 socket pin `RXD` |
| PD2 | ESP-01 RST (not used) | ESP-01 socket |
| PD3 | STA013 /RESET | - |
| PD4 | STA013 DATA_REQ (OUT/DATA) | - |
| PD5-PD7 | free | header JP6 "IO" |

The UART runs at 921600 baud with 0 % error (14.7456 MHz / 16). The firmware sends MP3 data to the STA013 by SPI
only while DATA_REQ is high, at most 32 bytes per call.

## Power

- **5 V** comes from the mini-USB socket X1 (power only, the data lines are not connected) through the jumper/fuse
  JP1, or from the 5 V header JP3 (in the author's setup from the Pico board, see [below](#connection-to-the-pico-board)).
- The LD1117 (IC2) makes **3.3 V** for the ATmega328P, the STA013 and the ESP-01 socket. The whole logic runs on
  3.3 V; that is why the board connects directly to the Pico.
- The CS4334 runs on **5 V** through the choke L1 (100-470 µH) with 1 µF and 100 nF.
- The ATmega328P runs at 14.7456 MHz on 3.3 V. Strictly, the datasheet's speed grade allows about 13 MHz at 3.3 V;
  the author's board runs reliably, but keep it in mind if yours does not.
- Brown-out detection is off (extended fuse 0xFF).

## Audio output

The CS4334 outputs (DC-biased) go through 3.3 µF coupling capacitors (C19,
C20) with 10 kΩ to ground (R12, R13), then 560 Ω series resistors (R14, R15) and 3.3 nF to ground (C22, C23) to the
cinch sockets XL/XR. Connect an amplifier or active speakers (line level), not headphones. Wire pads LOUT/ROUT carry
the same signals. R8/R10 (270 kΩ) with R9/R11 (0 Ω) load the DAC outputs to ground.

## Connectors

| Connector | Pins |
|---|---|
| J1 ISP (2 x 3, ML6) | 1 MISO, 3 SCK, 4 MOSI, 5 /RESET, 6 GND; **pin 2 (VTG) is not connected** - the programmer does not power the board and must work at 3.3 V |
| JP1 FUSE | 5 V from X1 to the board |
| JP2 I2C | 3.3 V, SCL, SDA, GND (the STA013's bus) |
| JP3 5V | 5 V supply input, GND |
| JP4 SPI | 3.3 V, SCK, MISO, MOSI, CS (BIT_EN), GND |
| JP5 3.3V | 3.3 V, GND (measuring point) |
| JP6 IO | 3.3 V, PD5, PD6, PD7, GND |
| JP7 CON | 3.3 V, PC0-PC5, GND |
| X1 | mini-USB, 5 V only |
| XL, XR | cinch sockets, left/right line out |
| IC5 | ESP-01 socket: VCC (3.3 V), GND, TXD -> PD0, RXD <- PD1, RST <- PD2, CH_PD 10 kΩ to 3.3 V |

**ISP programming:** MOSI and SCK also go to the STA013, which is a 3.3 V part. Use a programmer with **3.3 V levels**
(for example a USBasp with a 3.3 V jumper or a 3.3 V variant) and power the board from its own 5 V while programming.

## Connection to the Pico board

Two data wires into the ESP-01 socket (with the ESP-01 removed) and the supply on JP3:

| Pico board | MP3 board | Signal |
|---|---|---|
| GP8 (UART1 TX) | ESP-01 socket pin `TXD` | -> ATmega RXD (PD0) |
| GP9 (UART1 RX) | ESP-01 socket pin `RXD` | <- ATmega TXD (PD1) |
| 5 V (VCC) | JP3 pin 1 (VCC) | 5 V |
| GND | JP3 pin 2 (GND) | GND |

With its own 5 V on X1 the board needs only TX, RX and GND (the ESP-01 socket pin `GND` works too). Instead of the
Pico board, a PC with a USB-serial adapter set to **3.3 V** can be the host (TX, RX and GND, adapter TX to `TXD`;
power the board from X1); see [building.md](building.md#self-test-with-a-pc). The protocol is described in
[stream-protocol.md](../stream-protocol.md).
