#!/usr/bin/env python3
"""Host side of the MP3Player serial stream protocol (docs/stream-protocol.md).

Usage (Windows: start with `py`):
  py mp3stream.py --port COMx info
  py mp3stream.py --port COMx play book.mp3 [--vol 10]
  py mp3stream.py --port COMx status | stop | pause | resume | vol <n>
  py mp3stream.py selftest            # device simulator with error injection, no hardware

Requires pyserial for the hardware commands (`py -m pip install pyserial`).
"""
import argparse
import random
import sys
import time

PROTO_VERSION = 1
SYNC = 0xA5
GAP_S = 0.002          # max gap between two bytes of one frame
T_RETRY_S = 0.030      # device: repeat a request after this time

# ---------------------------------------------------------------------------
# CRC-8 Dallas/Maxim (poly 0x31 reflected = 0x8C, init 0) - same as LibCrc8
# ---------------------------------------------------------------------------


def _make_table():
    table = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ 0x8C if c & 1 else c >> 1
        table.append(c)
    return table


CRC8_TABLE = _make_table()


def crc8(data, crc=0):
    for b in data:
        crc = CRC8_TABLE[crc ^ b]
    return crc


assert crc8(b"123456789") == 0xA1


def frame(ftype, arg, payload=b""):
    """Builds one frame: SYNC TYPE ARG LEN PAYLOAD CRC."""
    body = bytes((ord(ftype), arg & 0xFF, len(payload))) + bytes(payload)
    return bytes((SYNC,)) + body + bytes((crc8(body),))


class FrameParser:
    """Receiver rules of §2: hunt for SYNC, check type/length/CRC, drop on gaps."""

    def __init__(self, max_len):
        self.max_len = max_len          # dict TYPE letter -> max LEN
        self.buf = bytearray()
        self.last_t = None
        self.discarded = 0

    def feed(self, data, now):
        if self.buf and self.last_t is not None and now - self.last_t > GAP_S:
            self.buf.clear()
            self.discarded += 1
        if data:
            self.buf += data
            self.last_t = now
        frames = []
        buf = self.buf
        while buf:
            if buf[0] != SYNC:
                i = buf.find(SYNC)
                del buf[:len(buf) if i < 0 else i]
                continue
            if len(buf) < 4:
                break
            ftype = chr(buf[1])
            length = buf[3]
            if ftype not in self.max_len or length > self.max_len[ftype]:
                del buf[0]
                self.discarded += 1
                continue
            total = 5 + length
            if len(buf) < total:
                break
            if crc8(buf[1:4 + length]) != buf[4 + length]:
                del buf[0]
                self.discarded += 1
                continue
            frames.append((ftype, buf[2], bytes(buf[4:4 + length])))
            del buf[:total]
        return frames


def strip_id3v2(data):
    """Removes a leading ID3v2 tag (the STA013 would try to decode pictures)."""
    if len(data) >= 10 and data[:3] == b"ID3":
        size = (data[6] << 21) | (data[7] << 14) | (data[8] << 7) | data[9]
        footer = 10 if data[5] & 0x10 else 0
        return data[10 + size + footer:]
    return data


# ---------------------------------------------------------------------------
# Host logic (§4.3)
# ---------------------------------------------------------------------------


class HostStreamer:
    def __init__(self, data, n, w):
        self.data = data
        self.n = n
        self.w = w
        self.chunks = max(1, (len(data) + n - 1) // n)   # last one is always F
        self.next = 0
        self.sent_new = 0
        self.resent = 0
        self.ignored = 0

    def _chunk(self, k):
        part = self.data[k * self.n:(k + 1) * self.n]
        return frame("F" if k == self.chunks - 1 else "D", k, part)

    def on_request(self, s):
        """Returns the frame(s) to send for request R s, or None.

        A request up to W-1 positions ahead of `next` means earlier requests were lost;
        the device requests in order, so all chunks from `next` up to s are wanted."""
        ahead = (s - self.next) & 0xFF
        if self.next < self.chunks and ahead < self.w:
            out = bytearray()
            while self.next < self.chunks and ahead >= 0:
                out += self._chunk(self.next)
                self.next += 1
                self.sent_new += 1
                ahead -= 1
            return bytes(out)
        for k in range(max(0, self.next - self.w), self.next):
            if k & 0xFF == s:
                self.resent += 1
                return self._chunk(k)
        self.ignored += 1
        return None

    @property
    def bytes_sent(self):
        return min(len(self.data), self.next * self.n)


HOST_RX_TYPES = {"R": 0, "A": 255, "H": 255, "E": 0, "T": 255}
DEV_RX_TYPES = {"D": 255, "F": 255, "C": 255}

RESULTS = {0: "OK", 1: "unknown command", 2: "bad argument", 3: "not possible now", 4: "STA013 error"}
STATES = {0: "idle", 1: "buffering", 2: "playing", 3: "paused", 4: "draining"}


# ---------------------------------------------------------------------------
# Hardware side
# ---------------------------------------------------------------------------


class Link:
    def __init__(self, port, baud):
        try:
            import serial
        except ImportError:
            sys.exit("pyserial missing: py -m pip install pyserial")
        self.ser = serial.Serial(port, baud, timeout=0.005)
        self.parser = FrameParser(HOST_RX_TYPES)

    def send(self, data):
        self.ser.write(data)

    def poll(self):
        data = self.ser.read(max(1, self.ser.in_waiting))
        frames = self.parser.feed(data, time.monotonic())
        for ftype, arg, payload in frames:
            if ftype == "T":
                print(f"[dev] {payload.decode('ascii', 'replace')}")
            elif ftype == "H":
                print(f"[dev] hello {describe_info(payload)}")
        return [f for f in frames if f[0] not in ("T",)]

    def command(self, code, payload=b"", timeout=1.0, tries=3):
        for _ in range(tries):
            self.send(frame("C", ord(code), payload))
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                for ftype, arg, data in self.poll():
                    if ftype == "A" and arg == ord(code):
                        if not data:
                            sys.exit(f"answer to {code} without result byte")
                        return data[0], data[1:]
        sys.exit(f"no answer to command {code}")


def describe_info(payload):
    """payload: info data as in the answer to I (without the result byte)."""
    if len(payload) < 3:
        return f"(short info {payload.hex()})"
    fw = payload[3:].decode("ascii", "replace")
    return f"protocol {payload[0]}, N={payload[1]}, W={payload[2]}, firmware '{fw}'"


def get_info(link):
    res, data = link.command("I")
    if res != 0:
        sys.exit(f"info failed: {RESULTS.get(res, res)}")
    if data[0] != PROTO_VERSION:
        sys.exit(f"device speaks protocol {data[0]}, this tool {PROTO_VERSION}")
    return data


def cmd_status(link):
    res, d = link.command("S")
    if res != 0 or len(d) < 9:
        sys.exit(f"status failed: {RESULTS.get(res, res)} {d.hex()}")
    u16 = lambda i: d[i] | (d[i + 1] << 8)
    print(f"state {STATES.get(d[0], d[0])}, slots {d[1]}, underruns {u16(2)}, discarded frames {u16(4)}, "
          f"repeated requests {u16(6)}, STA013 error 0x{d[8]:02X}")
    if len(d) > 9:                       # optional diagnosis counters (u16 LE each)
        extra = [u16(i) for i in range(9, len(d) - 1, 2)]
        print(f"  extra counters: {extra}")


def cmd_play(link, path, vol, pace_ms=0.0):
    info = get_info(link)
    n, w = info[1], info[2]
    print(f"device: {describe_info(info)}")
    with open(path, "rb") as f:
        data = strip_id3v2(f.read())
    if vol is not None:
        link.command("V", bytes((vol,)))
    host = HostStreamer(data, n, w)
    res, _ = link.command("P")
    if res != 0:
        sys.exit(f"play refused: {RESULTS.get(res, res)}")
    t0 = time.monotonic()
    shown = t0
    try:
        while True:
            for ftype, arg, payload in link.poll():
                if ftype == "R":
                    out = host.on_request(arg)
                    if out and pace_ms > 0:
                        step = 5 + host.n
                        for i in range(0, len(out), step):   # one frame, then a pause
                            link.send(out[i:i + step])
                            link.ser.flush()
                            time.sleep(pace_ms / 1000)
                    elif out:
                        link.send(out)
                elif ftype == "E":
                    print(f"\nend of stream after {time.monotonic() - t0:.1f} s, "
                          f"resent {host.resent}, ignored requests {host.ignored}")
                    cmd_status(link)
                    return
                elif ftype == "H":
                    sys.exit("\ndevice was reset during playback")
            now = time.monotonic()
            if now - shown >= 1.0:
                shown = now
                rate = host.bytes_sent * 8 / 1000 / max(0.001, now - t0)
                print(f"\r{host.bytes_sent / 1024:8.0f} / {len(data) / 1024:.0f} KB  "
                      f"{rate:6.1f} kbit/s  resent {host.resent}", end="", flush=True)
    except KeyboardInterrupt:
        print("\nstop")
        link.command("X")


# ---------------------------------------------------------------------------
# Device simulator (§4.2/§4.4) for the self test
# ---------------------------------------------------------------------------


class SimDevice:
    def __init__(self, n, w, byte_rate, send):
        self.n, self.w, self.rate, self.send = n, w, byte_rate, send
        self.parser = FrameParser(DEV_RX_TYPES)
        self.out = bytearray()
        self.done = False
        self.underruns = 0
        self.repeats = 0
        self._reset()

    def _reset(self):
        self.slots = [None] * self.w
        self.base = 0            # chunk index currently played
        self.pos = 0             # byte position inside it
        self.requested = {}      # chunk index -> time of last request
        self.final = None        # chunk index of F
        self.started = False
        self.in_gap = False
        self.budget = 0.0

    def _request(self, k, now):
        self.requested[k] = now
        self.send(frame("R", k))

    def receive(self, data, now):
        for ftype, arg, payload in self.parser.feed(data, now):
            if ftype == "C" and arg == ord("P"):
                self._reset()
                self.send(frame("A", arg, b"\x00"))
                for k in range(self.w):
                    self._request(k, now)
            elif ftype in ("D", "F"):
                if ftype == "D" and len(payload) != self.n:
                    continue
                for k in list(self.requested):
                    if k & 0xFF == arg and self.slots[k % self.w] is None:
                        self.slots[k % self.w] = payload
                        del self.requested[k]
                        if ftype == "F":
                            self.final = k
                            for j in [j for j in self.requested if j > k]:
                                del self.requested[j]
                        break

    def tick(self, now, dt):
        for k, t in list(self.requested.items()):
            if now - t >= T_RETRY_S:
                self.repeats += 1
                self._request(k, now)
        if self.done:
            return
        if not self.started:
            full = all(s is not None for s in self.slots)
            if full or self.final is not None:
                self.started = True
            else:
                return
        self.budget += self.rate * dt
        while self.budget >= 1:
            slot = self.slots[self.base % self.w]
            if slot is None:
                if not self.in_gap:
                    self.underruns += 1
                    self.in_gap = True
                self.budget = 0
                return
            self.in_gap = False
            take = min(int(self.budget), len(slot) - self.pos)
            self.out += slot[self.pos:self.pos + take]
            self.pos += take
            self.budget -= take
            if self.pos >= len(slot):
                self.slots[self.base % self.w] = None
                if self.base == self.final:
                    self.send(frame("E", self.base))
                    self.done = True
                    return
                self.base += 1
                self.pos = 0
                ahead = self.base + self.w - 1
                if self.final is None and ahead not in self.requested:
                    self._request(ahead, now)


class SimLine:
    """One direction of the UART: serialisation at the baud rate plus byte errors."""

    def __init__(self, baud, p_flip, p_drop, rng):
        self.byte_time = 10.0 / baud
        self.p_flip, self.p_drop, self.rng = p_flip, p_drop, rng
        self.queue = bytearray()
        self.busy_until = 0.0
        self.credit = 0.0

    def write(self, data):
        self.queue += data

    def deliver(self, dt):
        self.credit = min(self.credit + dt / self.byte_time, len(self.queue) + 1)
        cnt = min(int(self.credit), len(self.queue))
        self.credit -= cnt
        out = bytearray()
        for b in self.queue[:cnt]:
            r = self.rng.random()
            if r < self.p_drop:
                continue
            if r < self.p_drop + self.p_flip:
                b ^= 1 << self.rng.randrange(8)
            out.append(b)
        del self.queue[:cnt]
        return bytes(out)


def simulate(name, size, kbit, n=128, w=8, baud=921600, p_flip=0.0, p_drop=0.0,
             lat=(0.001, 0.003), seed=1, dt=0.0002, stress=False):
    rng = random.Random(seed)
    data = bytes(rng.randrange(256) for _ in range(size))
    to_dev = SimLine(baud, p_flip, p_drop, rng)
    to_host = SimLine(baud, p_flip, p_drop, rng)
    dev = SimDevice(n, w, kbit * 1000 / 8, to_host.write)
    host = HostStreamer(data, n, w)
    host_parser = FrameParser(HOST_RX_TYPES)
    pending = []                         # (time, frame) waiting for the host's reaction time
    now = 0.0
    to_dev.write(frame("C", ord("P")))
    limit = size / (kbit * 125) * 3 + 2
    while not dev.done and now < limit:
        now += dt
        dev.receive(to_dev.deliver(dt), now)
        for f in host_parser.feed(to_host.deliver(dt), now):
            due_t = max(now + rng.uniform(*lat), pending[-1][0] if pending else 0.0)
            pending.append((due_t, f))          # a serial line never reorders
        due = [p for p in pending if p[0] <= now]
        pending = [p for p in pending if p[0] > now]
        for _, (ftype, arg, _payload) in due:
            if ftype == "R":
                out = host.on_request(arg)
                if out:
                    to_dev.write(out)
        dev.tick(now, dt)
    bad = sum(1 for k in range(0, size, n) if dev.out[k:k + n] != data[k:k + n]) if dev.done else -1
    ok = dev.done and (bad == 0 or stress)
    verdict = ("PASS" if bad == 0 else "INFO") if ok else "FAIL"
    print(f"{verdict}  {name:34s} {size // 1024:4d} KB {kbit:3d} kbit/s  "
          f"underruns {dev.underruns:3d}  repeats {dev.repeats:4d}  resent {host.resent:4d}  "
          f"discarded dev/host {dev.parser.discarded}/{host_parser.discarded}  bad chunks {bad}  t={now:.1f}s")
    return ok


def cmd_selftest():
    rng_check = frame("R", 3)
    assert FrameParser(HOST_RX_TYPES).feed(b"\x00\xa5" + rng_check, 0.0) == [("R", 3, b"")]
    cases = [
        dict(name="clean link", size=64 * 1024, kbit=128),
        dict(name="clean, 320 kbit/s", size=64 * 1024, kbit=320),
        dict(name="stream length multiple of N", size=128 * 300, kbit=128),
        dict(name="tiny stream (< N)", size=50, kbit=128),
        dict(name="0.1 % bit flips", size=64 * 1024, kbit=128, p_flip=0.001),
        dict(name="0.5 % bit flips + 0.1 % drops", size=64 * 1024, kbit=128, p_flip=0.005, p_drop=0.001,
             stress=True),
        dict(name="PC latency 2..20 ms, 128 kbit/s", size=64 * 1024, kbit=128, lat=(0.002, 0.020)),
        dict(name="PC latency 2..20 ms, 320 kbit/s", size=64 * 1024, kbit=320, lat=(0.002, 0.020)),
        dict(name="sequence wrap (> 256 chunks)", size=200 * 1024, kbit=192, p_flip=0.002),
        dict(name="0.1 % drops, PC latency 2..20 ms", size=64 * 1024, kbit=128, p_drop=0.001, lat=(0.002, 0.020)),
    ]
    results = [simulate(**c) for c in cases]
    print(f"{sum(results)}/{len(results)} passed (underruns are allowed, data must be identical; "
          f"INFO = stress case, CRC-8 lets ~1/256 of the destroyed frames through)")
    return 0 if all(results) else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port, e.g. COMx or /dev/ttyUSB0")
    ap.add_argument("--baud", type=int, default=921600)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("info")
    sub.add_parser("status")
    sub.add_parser("stop")
    sub.add_parser("pause")
    sub.add_parser("resume")
    p_vol = sub.add_parser("vol")
    p_vol.add_argument("value", type=int)
    p_play = sub.add_parser("play")
    p_play.add_argument("file")
    p_play.add_argument("--vol", type=int)
    p_play.add_argument("--pace", type=float, default=0.0, metavar="MS",
                        help="diagnosis: pause after every data frame")
    sub.add_parser("selftest")
    args = ap.parse_args()

    if args.cmd == "selftest":
        return cmd_selftest()
    if not args.port:
        ap.error("--port is required")
    link = Link(args.port, args.baud)
    if args.cmd == "info":
        print(describe_info(get_info(link)))
    elif args.cmd == "status":
        cmd_status(link)
    elif args.cmd == "play":
        cmd_play(link, args.file, args.vol, args.pace)
    else:
        code, payload = {"stop": ("X", b""), "pause": ("Z", b"\x01"), "resume": ("Z", b"\x00"),
                         "vol": ("V", bytes((args.value & 0xFF,)) if args.cmd == "vol" else b"")}[args.cmd]
        res, _ = link.command(code, payload)
        print(RESULTS.get(res, res))
    return 0


if __name__ == "__main__":
    sys.exit(main())
