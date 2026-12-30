# Pico board - using the player

Contents:

- [First start](#first-start)
- [WiFi and network settings](#wifi-and-network-settings)
- [The listener page `/`](#the-listener-page-)
- [The administration page `/admin`](#the-administration-page-admin)
- [How the player behaves](#how-the-player-behaves)
- [Internet radio](#internet-radio)
- [HTTP API](#http-api)
- [Console](#console)
- [LED](#led)

## First start

1. Connect the MP3 board ([hardware.md](hardware.md#cable-to-the-mp3-board)) and an amplifier or active speakers to
   its line output. Power both boards.
2. Open a serial terminal on the console: the Pico W's USB port (`COMx` on Windows, `/dev/ttyACM0` on Linux) or the
   USB-serial converter on UART0, 115200 baud 8N1. Every 5 s a status line appears.
3. A new NAND has no file system yet (status line `nand no-fs`): press **`F`** twice within 3 s (about 0.1 s,
   about 255 MB free).
4. Enter the WiFi settings (next section). After the restart the status line shows `wifi connected, ip ...`.
5. Open `http://mp3player.local/` (or the IP address) on your phone; `/admin` on the PC to upload files.

## WiFi and network settings

The Pico W joins one 2.4 GHz WiFi network as a station (WPA2-PSK or open). The settings live in the last sector of
the program flash and survive re-flashing.

**On the console:** press **ESC** - the prompt `> ` appears, the status lines pause and the LED is on. Then:

| Command | Meaning |
|---|---|
| `?` | help |
| `C` | show the settings (the password is masked) |
| `W <ssid>` | WiFi network (`W` alone: none = offline) |
| `P <password>` | WiFi password (`P` alone: open network) |
| `D` | DHCP (default) |
| `I <ip> <mask> <gateway> [<dns>]` | static address, e.g. `I 192.168.1.50 255.255.255.0 192.168.1.1` |
| `N <hostname>` | host name for mDNS (a-z 0-9 -; default `mp3player`) |
| `X` | save and restart |
| `Q` | leave setup without saving |

A password of 64 hex digits (raw PSK) is not supported. The host name is announced by mDNS as `<hostname>.local`
(service `_http._tcp`). Some phones (Android in particular) do not resolve `.local` names - use a static address or a
DHCP reservation and bookmark the IP.

**With the tools** (Python 3 + pyserial):

```bash
py tools/console.py setup --port COMx "W MyNetwork" "P my-password" C X     # Linux: python3 ... --port /dev/ttyACM0
py tools/console.py port --serial <SERIAL>                                   # Windows: COM port of a board by serial
py tools/set_wifi.py --serial <SERIAL>                                       # Windows: from tools/wifi.local.txt
```

`console.py setup` sends ESC and the given lines and ends with `Q` unless the lines contain `X` or `Q`.
`set_wifi.py` reads the SSID (line 1) and the password (line 2) from `tools/wifi.local.txt` - a file you create and
that is never committed (it is in `.gitignore`) - and masks the password in its output. The password must be empty (open network) or 8 to 63 characters.
`console.py port` and `--serial` find the board's port in the Windows device list, so they work on Windows only;
`console.py setup --port` works everywhere. `set_wifi.py` has only `--serial` and therefore runs on Windows only - on
other systems use `console.py setup --port` as above.

## The listener page `/`

![Listener page](../images/web-listener-phone.png)

Made for the phone: choose a **group**, then Play/Pause, Stop, -30 s/+30 s, -10/previous/next/+10 files and the volume
(3 dB steps). It shows the file, its number in the group, time and duration, and a line with WiFi signal, MP3 board
state and free space. The page asks for the status once a second while it is visible. On a PC it uses two columns.

![Listener page on a PC](../images/web-listener-desktop.png)

For a radio station it shows the station name, "Now playing: <title>" or the connection state, and the buffer fill;
the seek and +-10 keys are hidden, previous/next change the station.

![Listener page with a station](../images/web-radio-phone.png)

## The administration page `/admin`

![Administration page](../images/web-admin-desktop.png)

Three tabs:

- **Files:** the list in playing order with group, duration, bitrate and size; filter by name or group; select rows
  (header checkbox = all visible rows, Shift+click = range), then assign a group, move up/down, rename or delete (with
  a confirmation).
- **Upload:** several files at once or by drag and drop, one after the other, with progress per file and in total,
  cancel, target group. Names are checked first (at most 39 bytes; longer names are shortened, duplicates get `~n`)
  and so is the free space. **Add station** creates a station from a name and a URL (see below).
- **Groups:** name (up to 15 bytes) and colour of the groups 1-4, and the rewind time on resume (0-30 s).

Uploads go straight into the NAND (about 0.9 MB/s); playback goes on meanwhile. Only MPEG Layer III is accepted; a
leading ID3v2 tag is removed. An interrupted upload is dropped and its space is free again.

## How the player behaves

- **Groups:** every file has a group 0-4 (0 = none). Playing group 0 plays **all** files; groups 1-4 play their own
  files, in list order.
- **End of a file:** the next file of the group follows (a gap of some 30-50 ms). At the end of the group the player
  stops at its first file.
- **Remembered place:** one per group (file + position), saved every 5 s and on pause, stop and file change. Stop keeps
  the place. Changing the group pauses at that group's place.
- **Power-on:** no autostart - the player waits **paused** at the remembered place of the last group.
- **Resume:** after a pause of more than 2 s, Play goes back by the rewind time (default 5 s), to a frame boundary.
- **Seek:** +-30 s, exact for CBR files, approximated for VBR (Xing table or frame headers).
- **Volume:** attenuation 0-60 dB in 3 dB steps (STA013), kept in the FRAM.
- **MP3 board restarts or refuses a command:** the player pauses at the current place; Play goes on.

Storage: a file always occupies whole 128 KB blocks (on average half a block is lost per file); up to about 1000
files fit into the directory.

## Internet radio

A **station** is a small playlist file in the file list: `.m3u`/`.m3u8` (the first line that starts with `http://`;
a file with only the stream URL works too) or `.pls` (`File1=http://...`), at most 2 KB, URL at most 255 bytes. Upload
it like an MP3, or use **Add station** in `/admin` (creates `<name>.m3u`). Stations have no duration and no position;
they sit in the groups like audiobooks, so a group "Radio" with previous/next works as a station switch.

Play connects to the URL, follows redirects (301/302/303/307/308) and playlists returned by the server (at most 5
steps), strips the ICY metadata (the stream title shows on the listener page) and starts the MP3 board once 32 KB are
buffered. If the connection drops or stalls for 15 s, it reconnects after 2, 5, 10, 30, 30 ... s while the buffer
keeps playing.

`https://` works as well (also as a redirect target, e.g. public broadcasters redirect their `http://` URLs to an
HTTPS CDN): TLS 1.2 with ECDHE (RSA or ECDSA server keys, AES-GCM or ChaCha20-Poly1305), about 0.7 s for the
handshake. The connection is encrypted but the server certificate is **not checked** - a radio stream carries no
secrets; at worst someone in the network could feed a different stream.

Limits: **MP3 only** (AAC/OGG -> "format not supported
(MP3 only)"). Final errors pause the player on the station and show the reason. Titles are expected in UTF-8 (or
Latin-1).

## Display

With the optional OLED (see [hardware.md](hardware.md#display-optional)):

- **After power-on** for 10 s: firmware version, WiFi state and address.
- **After an operation** (any command or change through `/`, `/admin` or the API) and when the file changes, the
  state changes, the volume changes or a station reports an error or reconnects: on for **one minute**, then off.
  A new stream title alone does not switch it on (it is shown while the panel is on).
- Contents: group with play/pause/stop mark and the place in the group (`12/107`), the file or station name (two
  lines), for files time / duration and a progress bar, for stations the stream title (two lines) and the state with
  the buffer level or the error, the volume and the address (or the WiFi state).
- Text in a 5 x 7 font with German umlauts and sharp s; other characters show as `?`.

The panel is switched off hard (no dimming): an OLED keeps its picture only as long as it is lit, and switching it
off is the only real protection against burn-in.

## HTTP API

No authentication (LAN only). Every response closes the connection; up to 3 connections are served at once. `<slot>`
is the file's slot number from `/api/files` (stable while the file exists).

| Request | Meaning | Answer |
|---|---|---|
| `GET /api/status` | device (`version`, `serial`, uptime), `wifi`, `player` (`state`, `group`, `slot`, `pos`, `name`, `time_ms`, `dur_ms`, `volume_db`, `stream`; for a station also `radio`: `state`, `title`, `error`, `underruns`, `buffer_kb`), `storage` (`fs`, `files`, `total_mb`, `free_mb`, `upload`, `read_errors`), `board` (MP3 board `state`, `fw`) | 200 JSON |
| `GET /api/files` | `[{"slot":..,"pos":..,"name":"..","size":..,"group":..,"kbps":..,"dur_ms":..,"stream":false},...]` in list order | 200 JSON |
| `PUT /api/files/<name>` | upload (needs `Content-Length`); appended to the list, group 0 | 201; 409 name exists or upload running, 411, 415 not Layer III / bad station file, 507 NAND full |
| `GET /api/files/<slot>` | download (the stored data, without the ID3v2 tag) | 200 `audio/mpeg`, 404 |
| `POST /api/files/<slot>` | form `name=<new name>`, `group=0..4`, `pos=<new list position>` (any combination) | 200; 400, 404, 409 |
| `DELETE /api/files/<slot>` | delete | 204, 404, 409 |
| `GET /api/groups` | `{"rewind_s":5,"groups":[{"id":1,"name":"..","color":"#rrggbb"},...]}` | 200 JSON |
| `POST /api/groups` | form `id=1..4&name=..&color=%23rrggbb`, or `rewind=0..30` | 200; 400 |
| `POST /api/player` | form `cmd=play|pause|stop|next|prev`, `cmd=skip&n=<+-files>`, `cmd=seek&s=<+-seconds>`, `cmd=vol&db=<0..60>`, `cmd=group&g=<0..4>` | 200; 400; 409 refused by the MP3 board |

Names: 1 to 39 bytes UTF-8 (percent-encoded in the URL), no `/`, no control characters. Form bodies up to 256 bytes.
A rejected upload is answered at once and the rest of its body is read and discarded, so the client sees the status.

```bash
curl http://mp3player.local/api/status
curl -T chapter01.mp3 http://mp3player.local/api/files/chapter01.mp3       # upload
curl http://mp3player.local/api/files                                       # list
curl -o back.mp3 http://mp3player.local/api/files/3                         # download slot 3
curl -d "group=1&pos=0" http://mp3player.local/api/files/3                  # group 1, top of the list
curl -X DELETE http://mp3player.local/api/files/3
curl -d cmd=play http://mp3player.local/api/player
curl -d "cmd=seek&s=-30" http://mp3player.local/api/player
curl -d "id=1&name=Kids&color=%23ff8800" http://mp3player.local/api/groups
printf 'http://example.org:8000/stream.mp3\n' > station.m3u
curl -T station.m3u http://mp3player.local/api/files/station.m3u            # add a station
```

## Console

UART0 (GP28/GP13) and USB-CDC, 115200 baud. Start line:
`mp3pw <version> start, board pico_w, serial <SERIAL>, config stored|defaults`, then lines for the WiFi state, NAND and
FRAM. Every 5 s a status line:

```
mp3pw <version> alive <s> s, wifi <state>, ip <ip>, rssi <n>, host <name> pl <state> g<group> <pos>/<count>
<mm:ss>/<mm:ss> <name> dev <firmware|none> sent <KB> KB resent <n> ring <KB> KB wait <n> rxerr <n> nand <files>f <free>MB fram ok|none
```

(`pl`: player state, group, position in the group, time/duration, file name; `dev`: the MP3 board's firmware; then
the stream counters of the current file. For a station ` radio <state> "<title>"` follows the name.)

Keys in normal operation (ESC = setup, see above):

| Key | Action |
|---|---|
| `p` / `z` / `s` | play / pause / stop |
| `.` / `,` | next / previous file of the group |
| `>` / `<` | +30 s / -30 s |
| `+` / `-` | louder / quieter by 3 dB |
| `g` | next group (0 -> 1 -> ... -> 4 -> 0) |
| `i` | ask the MP3 board for its status |
| `l` | list the files: `<pos> <slot> <group> <size> <name>` |
| `n` | NAND info: JEDEC ID, status registers, bad blocks, ECC counters, file system |
| `b` | NAND bench (erase, program, read back at three SPI clocks) in block 2047; only with playback stopped |
| `F` | format the NAND file system - press twice within 3 s; deletes all files; only with playback stopped |
| `w` | write the built-in test MP3 (if any) as `test.mp3` and verify it |
| `f` | FRAM info and a short read/write test (the content is restored) |
| `u` | USB diagnosis (see [troubleshooting.md](troubleshooting.md#the-usb-port-does-not-appear)) |

## LED

| LED | Meaning |
|---|---|
| on | playing, or setup mode |
| short blink every second | WiFi connected, not playing |
| off | no WiFi (offline, connecting, waiting for the next try) and not playing |
