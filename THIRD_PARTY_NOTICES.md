# Third-Party Notices

MP3-Player-WiFi's own code, tools, documents and design files are by Mario Latzig and licensed under the MIT licence
(`LICENSE`). This file lists the third-party material that is part of the repository and the third-party software
that the built firmware images contain.

## In this repository

### STA013 configuration data (STMicroelectronics)

- Work: the initialisation and update table for the STA013 MP3 decoder (register/value pairs), published by
  STMicroelectronics for the STA013 and redistributed with many STA013 projects.
- Used for: `mp3station/include/sta013_config.h` (the table `STA013_INIT`, values unchanged); written to the decoder
  by the MP3 board firmware at every start, so it is part of `mp3station.hex`.
- License: **not covered by the MIT licence of this project.** The data are STMicroelectronics' work; no licence text
  came with them. They are included because the STA013 does not work without them. The rest of
  `mp3station/` is MIT.

### Unity (unit test framework)

- Project: Unity by ThrowTheSwitch.org, https://github.com/ThrowTheSwitch/Unity
- Used for: `lib/unity/` (unmodified), host unit tests only; not part of the firmware.
- License: MIT, Copyright (c) 2007-26 Mike Karlesky, Mark VanderVoord, & Greg Williams; full text in
  `lib/unity/LICENSE.txt`.

### Pico SDK import script

- Work: `pico_sdk_import.cmake` of the Raspberry Pi Pico SDK 2.3.1, https://github.com/raspberrypi/pico-sdk
- Used for: `pico_sdk_import.cmake` in the repository root (copied unchanged; locates the SDK for the build).
- License: BSD 3-Clause, Copyright (c) 2020 Raspberry Pi (Trading) Ltd. (text below).

### EAGLE libraries embedded in the design files

- `hardware/devboard-v2/dev-pi-pico-02.sch`/`.brd`: the parts U$1 and U$2 (device AT25FS010, package SO08WIDE) come from
  the `SparkFun-DigitalIC` library of SparkFun Electronics (https://github.com/sparkfun/SparkFun-Eagle-Libraries),
  licensed under CC BY-SA 4.0 (https://creativecommons.org/licenses/by-sa/4.0/); the library description with the
  notice is kept in both files. The VGA socket X2 comes from the Adafruit EAGLE library
  (https://github.com/adafruit/Adafruit-Eagle-Library, public domain). The libraries `RpiPico` (U1, most likely from
  https://github.com/Lobo-T/RPI-Pico-Eagle-lib), `ethernet-mikroavr` (U$5, from
  https://github.com/jimmisitepu88/library-eagle-mikroavr) and `ch340g` (U$4, origin unknown) carry no licence
  statement and are not covered by the MIT licence.
- `hardware/mp3station/mp3station-1.sch`/`.brd`: the libraries `esp8266modules` (IC5) and `cs4334` (IC4) carry no
  description and no licence statement, origin not recorded; they are not covered by the MIT licence.
- All other embedded parts come from the standard libraries of CadSoft EAGLE 6.5 and from the author's own library
  `BaseApp`.
- If you are an author of one of the libraries without a licence statement, please open an issue in this repository.

## Contained in the firmware images (not in this repository)

### Raspberry Pi Pico SDK (Pico board, `mp3pw.uf2`)

- Project: Raspberry Pi Pico SDK 2.3.1, https://github.com/raspberrypi/pico-sdk (boot stage 2, runtime, hardware
  libraries, USB stack TinyUSB, printf).
- License: BSD 3-Clause:

```
Copyright 2020 (c) 2020 Raspberry Pi (Trading) Ltd.

Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
   disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following
   disclaimer in the documentation and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote products
   derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

- Parts of the SDK under their own licences: TinyUSB (MIT, Copyright (c) 2018 hathach, `lib/tinyusb/LICENSE` in the
  SDK) and the printf implementation (MIT, Copyright (c) 2014-2019 Marco Paland,
  `src/rp2_common/pico_printf/LICENSE` in the SDK).

### cyw43-driver and the CYW43439 firmware (Pico board)

- Project: cyw43-driver by George Robotics, https://github.com/georgerobotics/cyw43-driver, as included in the Pico
  SDK 2.3.1 (`lib/cyw43-driver`), together with the Infineon CYW43439 WiFi firmware blob it loads into the wireless
  chip.
- Used for: WiFi of the Pico W; driver and firmware blob are linked into `mp3pw.uf2`.
- License: the Raspberry Pi licence of the driver (`LICENSE.RP` in the driver). **The software may only be used and
  redistributed together with RP2040 or another chip made by Raspberry Pi** - which is what the Pico W firmware does:

```
Copyright (C) 2019-2022 George Robotics Pty Ltd

Raspberry Pi Ltd (Licensor) hereby grants to you a non-exclusive license to
use this software solely with the Licensor's microcontroller chip (RP2040) or
any other semiconductor device produced by the Licensor. No other use is
permitted under the terms of this licence.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. The software can only be used and redistributed in conjunction with RP2040
   or any other semiconductor device produced by the Licensor.
2. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
3. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE LICENSOR AND COPYRIGHT OWNER "AS IS" AND ANY
EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE LICENSOR OR COPYRIGHT OWNER BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### lwIP (Pico board)

- Project: lwIP, https://savannah.nongnu.org/projects/lwip/, as included in the Pico SDK 2.3.1 (`lib/lwip`; TCP/IP,
  DHCP, DNS, mDNS).
- License: BSD 3-Clause:

```
Copyright (c) 2001, 2002 Swedish Institute of Computer Science.
All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
3. The name of the author may not be used to endorse or promote products
   derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR IMPLIED
WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT
SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT
OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING
IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY
OF SUCH DAMAGE.
```

### Mbed TLS (Pico board, https radio)

- Project: Mbed TLS 3.6, https://github.com/Mbed-TLS/mbedtls, as included in the Pico SDK 2.3.1 (`lib/mbedtls`; TLS
  client for https radio streams), together with lwIP's `altcp_tls_mbedtls` (BSD 3-Clause, see lwIP above).
- License: Mbed TLS is dual-licensed Apache-2.0 OR GPL-2.0-or-later; this project uses it under the **Apache License,
  Version 2.0** (full text: https://www.apache.org/licenses/LICENSE-2.0, also in the SDK at `lib/mbedtls/LICENSE`).
  Copyright The Mbed TLS Contributors. The firmware uses Mbed TLS unmodified; `include/mbedtls_config.h` (this
  project) only selects the features.

### C libraries of the toolchains

- Pico board: newlib and libgcc of the Arm GNU Toolchain. newlib is a collection of files under BSD-style and similar
  licences (`COPYING.NEWLIB`, https://sourceware.org/newlib/); libgcc is under the GPL with the GCC Runtime Library
  Exception, which needs no notice.
- MP3 board: avr-libc (modified BSD licence, https://github.com/avrdudes/avr-libc) and libgcc of avr-gcc (GPL with
  the GCC Runtime Library Exception).
