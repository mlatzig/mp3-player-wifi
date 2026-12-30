# MP3 board - building and programming

The firmware is in [`mp3station/`](../../mp3station/): C++ for avr-gcc, built with GNU make. Every release also has a
ready `mp3station.hex`.

Contents:

- [What you need](#what-you-need)
- [Build](#build)
- [Fuses](#fuses)
- [Programming](#programming)
- [Self test with a PC](#self-test-with-a-pc)

## What you need

| Tool | Notes |
|---|---|
| avr-gcc (avr-g++), avr-libc, binutils | Linux (Ubuntu/Debian): `sudo apt install gcc-avr avr-libc binutils-avr`. Windows: the AVR 8-bit toolchain from Microchip (or the one inside Arduino/Atmel Studio). |
| GNU make | Linux: `make`; Windows: for example the `make` of w64devkit or MSYS2. |
| avrdude | Linux: `sudo apt install avrdude`; programs the chip and the fuses. |
| ISP programmer with **3.3 V** levels | for example a USBasp set to 3.3 V (see [hardware.md](hardware.md#connectors)) |

## Build

```bash
make -C mp3station                                     # avr-gcc in the PATH
make -C mp3station AVR_PREFIX=/path/to/avr-gcc/bin/    # or name its folder (keep the trailing slash)
```

The result is `mp3station/build/mp3station.hex` (about 9 KB of the 32 KB flash, about 1.2 KB of the 2 KB RAM). The
options are fixed in the `Makefile`: `-mmcu=atmega328p -Os -fpack-struct -fshort-enums -DF_CPU=14745600
-DBAUD=921600 -DNDEBUG`, linked with `-lm`. The firmware version (`VERSION`) is set there as well.

`make -C mp3station clean` removes `mp3station/build/`.

## Fuses

The ATmega328P must run from the external 14.7456 MHz crystal. Set the fuses once per chip:

```bash
make -C mp3station fuses        # avrdude ... -U lfuse:w:0xff:m -U hfuse:w:0xd1:m -U efuse:w:0xff:m
```

| Fuse | Value | Meaning |
|---|---|---|
| low | 0xFF | external crystal (low-power oscillator, 8-16 MHz), slow start-up, no clock division (CKDIV8 off) |
| high | 0xD1 | SPI programming on, EEPROM kept on chip erase, no boot loader (BOOTRST off), no debugWIRE, reset pin active |
| extended | 0xFF | brown-out detection off |

A new chip runs from its internal 1 MHz clock; avrdude's `-B 10` (slow ISP clock, set in the `Makefile`) works for
both states.

## Programming

Connect the programmer to the 6-pin ISP header J1, power the board from its own 5 V (ISP pin 2 is not connected),
then:

```bash
make -C mp3station flash                                   # USBasp (default)
make -C mp3station flash PROGRAMMER=avrisp PORT=/dev/ttyUSB0   # another avrdude programmer and port
```

`flash` erases the chip and writes `build/mp3station.hex`. `PROGRAMMER` and `PORT` are passed to avrdude's `-c` and
`-P` (defaults `usbasp` and `usb`).

After a reset the firmware initialises the STA013 (hardware reset, ID check, configuration table) and sends a hello
frame `H` with its protocol version and firmware name on the UART.

## Self test with a PC

[`tools/mp3stream.py`](../../tools/mp3stream.py) is the PC version of the host side of the
[stream protocol](../stream-protocol.md) (Python 3; `pip install pyserial` for the serial commands).

Without hardware, it runs the protocol against a device simulator with error injection (bit errors, lost bytes,
latency, sequence number wrap):

```bash
python3 tools/mp3stream.py selftest          # Windows: py tools/mp3stream.py selftest
```

With the MP3 board: connect a USB-serial adapter set to **3.3 V** to the ESP-01 socket (adapter TX -> pin `TXD`,
adapter RX <- pin `RXD`, GND; the ESP-01 removed) and an amplifier to the line output:

```bash
python3 tools/mp3stream.py --port /dev/ttyUSB0 info              # protocol version, buffer sizes, firmware
python3 tools/mp3stream.py --port /dev/ttyUSB0 play book.mp3 --vol 10
python3 tools/mp3stream.py --port /dev/ttyUSB0 status            # state, underruns, discarded frames, STA013 error
python3 tools/mp3stream.py --port /dev/ttyUSB0 pause | resume | stop | vol 20
```

On Windows use `--port COMx`. `--vol` and `vol` take the attenuation in dB (0 = loudest). The adapter must manage
921600 baud (the author used a CH340). With a PC as host the author measured no audible drop-out up to
320 kbit/s CBR and VBR.
