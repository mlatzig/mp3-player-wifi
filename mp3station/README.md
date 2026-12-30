# MP3 board firmware

Firmware for the MP3 board (ATmega328P + STA013, 14.7456 MHz crystal). It plays an
MP3 stream received over the UART (921 600 baud, 8N1); the protocol is the contract in
[`../docs/stream-protocol.md`](../docs/stream-protocol.md).

Build and flash with GNU make and avr-gcc (leave `AVR_PREFIX` empty if the toolchain is
on `PATH`; keep the trailing slash):

```
make AVR_PREFIX=/path/to/avr-gcc/bin/
make flash PROGRAMMER=usbasp PORT=usb
make fuses
```

Hardware, fuses, programming and the self test are described in
[`../docs/mp3-board/`](../docs/mp3-board/).
