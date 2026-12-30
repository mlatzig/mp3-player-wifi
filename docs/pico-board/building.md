# Pico board - building and flashing

You do not have to build the firmware yourself: every release has a ready `mp3pw.uf2` (see the repository's
releases page). Build it when you want to change something.

Contents:

- [What you need](#what-you-need)
- [Build](#build)
- [Local settings: CMakeUserPresets.json](#local-settings-cmakeuserpresetsjson)
- [Unit tests on your computer](#unit-tests-on-your-computer)
- [Web pages without the board](#web-pages-without-the-board)
- [Flashing](#flashing)
- [Test MP3 in the firmware (optional)](#test-mp3-in-the-firmware-optional)

## What you need

| Tool | Notes |
|---|---|
| Raspberry Pi Pico SDK 2.x | Tested with 2.3.1, including its submodules (cyw43-driver, lwIP, mbedtls, tinyusb). Set the environment variable `PICO_SDK_PATH` to the SDK folder. |
| Arm GNU Toolchain (`arm-none-eabi-gcc`) | In the `PATH`, or its folder in `PICO_TOOLCHAIN_PATH`. Tested: 15.2.Rel1. |
| CMake 3.25 or newer, Ninja | The build uses CMake presets and the Ninja generator. |
| picotool and pioasm | Installed ones (`picotool_DIR`, `pioasm_DIR`), or the SDK builds them during the first build (needs a host C compiler and, for picotool, a network connection). |
| A host C compiler (`gcc`) | Only for the unit tests (Windows: w64devkit or MinGW-w64; Linux: the distribution's gcc). |
| Python 3 | Only for the tools in `tools/` (console, WiFi setup, web preview; `pyserial` for the serial ones). |

**Linux (Ubuntu/Debian):**

```bash
sudo apt install cmake ninja-build gcc g++ gcc-arm-none-eabi libnewlib-arm-none-eabi python3 python3-serial git
git clone --branch 2.3.1 --recurse-submodules https://github.com/raspberrypi/pico-sdk.git
export PICO_SDK_PATH=$PWD/pico-sdk
```

**Windows:** the easiest way to get the SDK, the toolchain, CMake, Ninja and picotool is the official Raspberry Pi
Pico installation (the Raspberry Pi Pico extension for VS Code). Point `PICO_SDK_PATH` to its SDK 2.x folder and put
the toolchain, CMake and Ninja into the `PATH`, or name them in your own presets (below).

## Build

In the repository folder:

```bash
cmake --preset default
cmake --build build          # -> build/mp3pw.uf2 (and mp3pw.elf, mp3pw.bin)
```

| Preset | Folder | Content |
|---|---|---|
| `default` | `build/` | the firmware for the Pico W |
| `host` | `build-host/` | unit tests with the host `gcc` |
| `release` | `build-release/` | like `default`, the files of a release |

The firmware is a Debug build (the tested configuration; it is fast enough). The web pages in `web/` are embedded at
build time. The version (also shown on the console, in `/api/status` and by `picotool info`) is set in one place,
`MP3PW_PROJECT_VERSION` in `CMakeLists.txt`. A post-build check makes sure the image leaves the last 4 KB flash sector
free: it holds the settings, which therefore survive re-flashing.

## Local settings: CMakeUserPresets.json

If you do not want to set environment variables, create a `CMakeUserPresets.json` next to `CMakePresets.json` (it is
in `.gitignore`) with your own paths, for example:

```json
{
  "version": 6,
  "configurePresets": [
    {
      "name": "local",
      "inherits": "default",
      "cacheVariables": {
        "PICO_SDK_PATH": "/home/me/pico-sdk",
        "PICO_TOOLCHAIN_PATH": "/opt/arm-gnu-toolchain",
        "picotool_DIR": "/home/me/picotool/lib/cmake/picotool"
      }
    },
    { "name": "local-host", "inherits": "host" }
  ]
}
```

Then `cmake --preset local` and `cmake --build build`. The cache variable `MP3PW_EXTRA_CMAKE` names an optional CMake
file that is included before `project()` (for a local toolchain set-up); empty means none.

## Unit tests on your computer

The core (`src/core/`: stream protocol, player, NAND file system, MP3 frame scanner, HTTP parser and API, radio
protocol, settings, position store) is plain C and runs on the PC against simulated devices (MP3 board with error
injection, NAND chip with bad blocks and power cuts, FRAM):

```bash
cmake --preset host
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

After adding a test file `test/unit/test_<name>.c`, run `tools/gen_test_main.sh` to update the test list.

## Web pages without the board

```bash
python3 tools/web_preview.py [--port 8080] [--no-board] [--busy N] [--rate KBPS]
```

serves `web/` at the firmware's paths with a small mock of the API (files, groups, a player with a simulated clock, a
few radio stations, uploads that only count bytes). Open `http://localhost:8080/` and `/admin`. The screenshots in
this documentation come from it.

## Flashing

The Pico W loads `.uf2` files in **BOOTSEL** mode: hold the BOOTSEL button while you connect the USB cable (on the
DevBoard V2 the board needs its own 5 V as well, see [hardware.md](hardware.md#power)). A drive `RPI-RP2` appears;
copy `mp3pw.uf2` onto it. The Pico restarts with the new firmware.

With [picotool](https://github.com/raspberrypi/picotool):

```bash
picotool load -x build/mp3pw.uf2              # board in BOOTSEL mode
picotool load -x -f build/mp3pw.uf2           # running board: picotool resets it into BOOTSEL first
picotool load -x -f --ser <SERIAL> build/mp3pw.uf2   # pick one of several boards by serial number
```

`-f` works because the firmware always keeps its USB-CDC interface (with the reset interface picotool uses). The
serial number is printed in the firmware's start line (`serial ...`) and in `/api/status`. On Windows, picotool needs
the WinUSB driver for the BOOTSEL interface "RP2 Boot (Interface 1)" once (install it with Zadig).

`tools/flash.sh` is the author's Windows wrapper around picotool (it insists on a serial number, or on exactly one
board in BOOTSEL mode). It takes picotool from `PATH` or from the `PICOTOOL` variable; `--bootsel` counts BOOTSEL
boards through PowerShell and therefore only works on Windows.

The Debug Probe (SWD) works too, as with any Pico W, but is not needed.

Flashing does not touch the settings (last flash sector), the NAND or the FRAM.

## Test MP3 in the firmware (optional)

For tests without uploads, an MP3 file can be built into the firmware:

```bash
cmake --preset default -DMP3PW_TEST_MP3=/path/to/test.mp3     # empty value = none
cmake --build build
```

Console key `w` then writes it to the NAND as `test.mp3` (group 1) and reads it back. The image must stay below the
flash size minus 4 KB, otherwise the build stops. Never commit the MP3 file.
