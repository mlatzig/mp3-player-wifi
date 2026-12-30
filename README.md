# MP3-Player-WiFi

An audiobook player and internet radio for the home LAN: a Raspberry Pi Pico W keeps MP3 files in an SPI-NAND
flash chip and streams them over a serial line to a small MP3 decoder board with an STA013. You control it from the
browser of your phone or PC.

![The Pico board and the MP3 board, connected by four wires](docs/images/mp3-player-wifi-boards.jpg)

*The Pico board (DevBoard V2 with a Pico W, NAND and FRAM) and the MP3 board (ATmega328P, STA013, CS4334); the cable
sits in the socket of the MP3 board's former ESP-01 module.*

## What it does

- **Audiobooks from the NAND:** 256 MB (W25N02KV), about 17 hours at 32 kbit/s. Upload MP3 files from the browser
  (several at once, with progress); the player removes ID3v2 tags and reads bitrate and duration from the frames.
- **Four groups** (for example one per book or per listener), each with a name and a colour. The player plays a
  group in list order, moves on to the next file at the end of a file, and **remembers the place in every group**
  (in an FRAM chip, every 5 s and on every pause, stop or file change). After a power cut it starts paused at that
  place; Play goes on with a short rewind (5 s, adjustable).
- **Web interface** without any framework, embedded in the firmware: the listener page `/` for the phone (large
  buttons: play/pause, stop, +-30 s, +-1/+-10 files, volume, group) and the administration page `/admin` for the PC
  (file table with filter and multiple selection, groups, order, rename, delete, upload, stations).
- **Internet radio over HTTP and HTTPS:** a station is a small playlist file (`.m3u`/`.pls`) in the file list, so stations sit
  in the groups like audiobooks. MP3 streams only (Icecast/Shoutcast, redirects, ICY titles); HTTPS with TLS 1.2, encrypted but without a
  certificate check.
- **Optional OLED display** (2.42", 128 x 64, SSD1309, SPI): group, file or station, time and progress or the
  stream title, volume, address. It is only on for a minute after an operation or a file change (burn-in
  protection) and 10 s after power-on.
- **Everything the STA013 decodes:** MPEG-1/2/2.5 Layer III, CBR and VBR, up to 320 kbit/s.
- An HTTP API (JSON) for scripts and `curl`, a serial console for setup and diagnosis, mDNS
  (`http://mp3player.local/`).

<p>
<img src="docs/images/web-listener-phone.png" alt="Listener page on a phone" width="260">
<img src="docs/images/web-radio-phone.png" alt="Listener page with a radio station" width="260">
</p>

![Administration page on a PC](docs/images/web-admin-desktop.png)

*The listener page (an audiobook, a radio station) and the administration page, from the preview mock
`tools/web_preview.py`.*

## How the two boards fit together

```
 phone / PC  --- WiFi (HTTP) ---  Pico board                         MP3 board
                                  Pico W                             ATmega328P (14.7456 MHz)
                                  W25N02KV NAND (MP3 files)  UART    STA013 MP3 decoder
                                  FM25V01 FRAM (positions)  ------>  CS4334 DAC  ---> line out (cinch)
                                  CH340 console (optional)  921600 baud
```

The Pico board does everything with files, network and the user interface. The MP3 board only decodes: its
ATmega asks for the next 128-byte chunk when the STA013's buffer has room, and the Pico answers from a 64 KB ring
buffer (4 s at 128 kbit/s). Both sides speak a small framed protocol with CRC-8, sequence numbers and repeats, the
[stream protocol](docs/stream-protocol.md). Four wires connect the boards: TX, RX, 5 V and GND, 3.3 V logic on both
sides; the MP3 board takes its 5 V from the Pico board.

## A special build

This is the author's own player, built from two boards he had: a Pico dev board and an MP3 board from 2016. Few
people will build exactly this. Parts of it may still be useful on their own:

- **STA013 control** from an ATmega (bit-banged I2C, configuration data, feeding the decoder by DATA_REQ) -
  `mp3station/`,
- **a robust UART stream** between a Pico and a small microcontroller (frames, CRC-8, flow control by request) -
  [docs/stream-protocol.md](docs/stream-protocol.md), `src/core/stream_host.c`, `tools/mp3stream.py`,
- **an SPI-NAND file system without FTL** for large, append-only files (W25N02KV, whole 128 KB blocks per file,
  directory in two alternating copies) - `src/core/nandfs.c`, `src/core/w25n.c`,
- **a small web player on lwIP** (raw TCP, uploads straight into the flash, static pages embedded in the firmware) -
  `src/core/api.c`, `src/hw/http_server.c`, `web/`.

## Security

The player is made for a **private home LAN** only. There is **no login** - everyone who can reach it can play,
upload and delete files (`/admin` too) - and it speaks **plain HTTP** only. Do not make it reachable from the
internet (no port forwarding, no exposed host). The WiFi password is never served over HTTP or printed on the console.

## Part 1 - the Pico board

A Raspberry Pi Pico W (RP2040 + CYW43439) with a W25N02KV SPI-NAND (MP3 files), an FM25V01 SPI-FRAM (positions and
settings) and optionally a CH340 USB-serial converter for the console. The author uses his DevBoard V2 (EAGLE files
in [hardware/devboard-v2/](hardware/devboard-v2/README.md)); a breadboard set-up with the same pins works as well.

| Document | Content |
|---|---|
| [docs/pico-board/hardware.md](docs/pico-board/hardware.md) | parts, pins, wiring, the cable to the MP3 board |
| [docs/pico-board/building.md](docs/pico-board/building.md) | Pico SDK, CMake presets, unit tests, flashing (BOOTSEL/picotool) |
| [docs/pico-board/using.md](docs/pico-board/using.md) | WiFi setup, web pages, groups, upload, stations, HTTP API, console keys, LED |
| [docs/pico-board/troubleshooting.md](docs/pico-board/troubleshooting.md) | USB, WiFi, NAND, no sound, radio errors |

Short version: build with `cmake --preset default` and `cmake --build build` (or take `mp3pw.uf2` from the
[releases](../../releases)), copy the `.uf2` to the Pico W in BOOTSEL mode, enter the WiFi name and password on the
console (ESC, `W <ssid>`, `P <password>`, `X`), then open `http://mp3player.local/`.

## Part 2 - the MP3 board

An ATmega328P at 14.7456 MHz with an STA013 MP3 decoder and a CS4334 stereo DAC, line output on two cinch sockets,
everything on 3.3 V except the DAC (5 V). The firmware (`mp3station/`, C++, GNU make) receives the stream at
921600 baud and feeds the decoder. EAGLE files and the parts list: [hardware/mp3station/](hardware/mp3station/README.md).

| Document | Content |
|---|---|
| [docs/mp3-board/hardware.md](docs/mp3-board/hardware.md) | circuit, pins, power, audio output, the connection to the Pico board |
| [docs/mp3-board/building.md](docs/mp3-board/building.md) | avr-gcc and make, fuses, programming (ISP), self test with `tools/mp3stream.py` |
| [docs/stream-protocol.md](docs/stream-protocol.md) | the contract between both boards |

Short version: `make -C mp3station`, then `make -C mp3station fuses flash` with a 3.3 V ISP programmer (or take
`mp3station.hex` from the [releases](../../releases)). Without the Pico board, a PC with a 3.3 V USB-serial adapter
can play a file: `python3 tools/mp3stream.py --port /dev/ttyUSB0 play book.mp3`.

## Repository

| Path | Content |
|---|---|
| `src/core/`, `include/mp3pw/` | Pico firmware core (plain C, unit-tested on the PC) |
| `src/hw/` | Pico firmware hardware part (WiFi, HTTP server, UART/DMA, NAND, FRAM) |
| `web/` | the web pages (embedded at build time) |
| `test/unit/`, `lib/unity/` | unit tests (Unity) |
| `tools/` | console, WiFi setup, web preview, stream tool for the PC |
| `mp3station/` | MP3 board firmware (ATmega328P) |
| `docs/` | documentation |
| `hardware/` | EAGLE files of both boards |

## Licences

MP3-Player-WiFi (firmware of both boards, tools, documents, the design files in `hardware/`) is licensed under the
MIT licence ([`LICENSE`](LICENSE)). Exceptions: the STA013 configuration data in
`mp3station/include/sta013_config.h` come from STMicroelectronics and are not covered by the MIT licence; the Pico
firmware image contains the Pico SDK, lwIP, Mbed TLS (Apache 2.0) and the cyw43 driver with the CYW43439 firmware (the latter may only be
used with Raspberry Pi chips); some library parts embedded in the EAGLE files keep their own licences. Details:
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

## Family

Other projects by the same author on the same kind of hardware:
[RP2AT-VGA](https://github.com/mlatzig/rp2at-vga) (a 286 PC emulator on the DevBoard V2, origin of the W25N driver
here) and [RP2AT-UART](https://github.com/mlatzig/rp2at-uart).
