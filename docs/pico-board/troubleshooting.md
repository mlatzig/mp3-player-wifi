# Pico board - troubleshooting

Contents:

- [The board does not start](#the-board-does-not-start)
- [The USB port does not appear](#the-usb-port-does-not-appear)
- [WiFi](#wifi)
- [The web page is slow or a request times out](#the-web-page-is-slow-or-a-request-times-out)
- [NAND](#nand)
- [FRAM](#fram)
- [No sound](#no-sound)
- [Radio](#radio)

## The board does not start

- **DevBoard V2:** the Pico W's own regulator is switched off; the board needs its 5 V (USB-B socket or 5 V header).
  The Pico W's USB cable alone does not start it.
- Check the 3.3 V at the board (JP5 on the DevBoard V2) and that the Pico W sits right in its socket. Without any
  console output, look at the LED: it blinks once a second as soon as the WiFi is connected.

## The USB port does not appear

Sometimes, right after flashing, the PC misses the Pico W's USB attach: the firmware runs (the console on UART0 and
the web page work), but no COM port / `ttyACM` appears. The firmware detects this - no USB bus reset within 3 s after
the start - and pulls its USB pull-up away for 100 ms so the PC sees a new attach (at most 3 tries, 5 s apart).

If the port still does not appear, press **`u`** on the UART0 console: it prints the USB controller state. "pull-up
on" with "SOF 0" and address 0 means the PC has not noticed the device; unplug and replug the cable, or reset the
board. Without a USB cable this is harmless.

## WiFi

- **Only 2.4 GHz** networks (CYW43439). WPA2-PSK or open; a 64-hex-digit raw PSK is not supported.
- **The first join after a reset often fails** (`wifi: failed`); the firmware tries again after 5 s and then every
  30 s, so a connection after about 15 s is normal.
- **Wrong password:** the driver usually reports `failed`, not an authentication error. Check the settings with ESC,
  `C`.
- **`mp3player.local` does not resolve:** many Android phones do not resolve mDNS names. Use the IP address from the
  status line (or `/api/status`), best with a static address (`I ...` in setup) or a DHCP reservation.
- WiFi is lost: playback goes on from the buffer (audiobooks entirely, radio until the buffer is empty); the firmware
  reconnects by itself.

## The web page is slow or a request times out

The server handles 3 connections at once; further ones are reset. A browser with an upload and the status polling
of another tab is fine; many parallel scripts are not. Directory changes (end of an upload, delete, rename, group,
move) pause the main loop for about 40-50 ms - playback is not affected (the ring buffer holds seconds of audio).

## NAND

- `nand none` in the status line: the chip does not answer. Check the bridges/wires for SCK, MOSI, MISO and CS
  (GP18, GP19, GP20, GP26), the pull-ups on /WP and /HOLD, and that the chip is the 3.3 V **W25N02KVZEIE**.
- `nand no-fs`: the chip works but has no (valid) file system - format with `F` twice (deletes everything).
- **SPI clock:** the firmware uses 31.25 MHz. The bench (`b`) tries 20.8 MHz (really 15.6 MHz - the SDK divider
  rounds down), 31.25 MHz and 62.5 MHz; on the author's board 62.5 MHz fails, the two others run without errors. If
  31.25 MHz shows errors on your wiring, shorten the lines; a series resistor of about 33-39 Ω in SCK may help against
  ringing.
- Read errors that ECC cannot correct are counted (`storage.read_errors` in `/api/status`); the player skips the page
  (a short click).
- The file system has no journal: a power cut during an upload or a directory change loses at most that change (the
  directory has two copies, the newer valid one wins).

## FRAM

`fram none` at the start: the FM25V01 does not answer (check CS on GP27 and the shared SPI lines). The player then
works, but starts at the beginning after every power-on and forgets volume, group names and colours. Key `f` shows
the chip ID and runs a short test.

## No sound

1. `/api/status` -> `board.state` (also on the listener page): `no device` means the MP3 board does not answer.
   - Check the cable: GP8 -> socket pin `TXD`, GP9 -> socket pin `RXD`, GND. TX and RX swapped is the usual mistake.
   - The ESP-01 module must be out of its socket, the MP3 board powered and programmed (fuses set for the crystal).
   - Key `i` on the console asks the board for its status; the status line shows `dev <firmware>` once the board
     answered.
2. The board answers but stays silent: check the volume (attenuation 60 dB is silence) and the amplifier. Without the
   Pico board, test the MP3 board with a PC: [mp3-board/building.md](../mp3-board/building.md#self-test-with-a-pc).
3. Drop-outs: the status line counts `resent` chunks and `rxerr` (UART receive errors); both should stay 0. Values
   above 0 point to the cable (length, ground).

## Radio

| Message | Meaning |
|---|---|
| `connect failed` with an `https://` station | the server or the network is unreachable, or the server offers no TLS 1.2 with ECDHE key exchange (TLS 1.3 only); try the station's `http://` URL |
| `format not supported (MP3 only)` | AAC or Ogg stream; many stations offer an MP3 stream as well |
| HTTP 4xx, `bad response`, no stream in the playlist | wrong URL; final, the player pauses on the station |
| `reconnecting` | the connection dropped; retries after 2, 5, 10, 30 s ... |
| strange characters in the title | the server sends the title neither in UTF-8 nor in Latin-1 (for example cp1251) |

`radio.underruns` in `/api/status` counts moments with an empty buffer; with a stable WiFi it stays 0.
