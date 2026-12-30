#!/usr/bin/env python3
"""Local preview of the web pages without the board.

Serves web/ at the firmware paths (/, /admin, /style.css, /app.js) and answers the API with a small stateful
mock (file list, player with a simulated clock, uploads that only count bytes, groups).

Usage:
    py tools/web_preview.py [--port 8080] [--no-board] [--busy N] [--rate KBPS]

    --no-board   MP3 board missing: board.state "no device", play is refused with 409
    --busy N     every N-th player command answers 409 (exercises the "busy" hint)
    --rate KBPS  upload speed of the mock in KB/s (default 400, so the progress bars move)

Standard library only. HTML/CSS/JS are re-read on every request and sent with no-store, so edits show at once.
"""
import argparse
import json
import os
import random
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, unquote

HERE = os.path.dirname(os.path.abspath(__file__))
WEB = os.path.join(os.path.dirname(HERE), "web")
PAGES = {
    "/": ("index.html", "text/html; charset=utf-8"),
    "/admin": ("admin.html", "text/html; charset=utf-8"),
    "/style.css": ("style.css", "text/css"),
    "/app.js": ("app.js", "application/javascript"),
}
CAPACITY = 240 * 1024 * 1024   # bytes of the mock storage
NAME_MAX = 39
GROUP_NAME_MAX = 15
GROUPS = 5                     # 0 = all files, 1-4 = groups


class Mock:
    def __init__(self, no_board, busy):
        self.lock = threading.Lock()
        self.no_board = no_board
        self.busy = busy
        self.cmds = 0
        self.t0 = time.monotonic()
        self.files = []
        self.next_slot = 0
        demo = [("track_%02d.mp3" % i, 1, 32, 1500 + 37 * i) for i in range(1, 8)]
        demo += [("crime_part%d.mp3" % i, 2, 48, 2400 + 301 * i) for i in range(1, 5)]
        demo += [("long_night.mp3", 0, 32, 4 * 3600 + 125)]
        for name, group, kbps, secs in demo:
            self._add(name, kbps * 125 * secs, group, kbps)
        # stations: small playlist files (stream:true); "Secure FM" shows the https error, "Flaky" retries
        for name, group in (("Example Radio.m3u", 3), ("Jazz Live.pls", 3), ("Secure FM.m3u", 3), ("Flaky Radio.m3u", 0)):
            self._add(name, 40, group, stream=True)
        self.groups = [None, {"name": "Bike", "color": "#3fa9f5"}, {"name": "Crime", "color": "#e0533c"},
                       {"name": "", "color": "#7ac943"}, {"name": "", "color": "#c27ce0"}]
        self.rewind = 5
        self.state = "stopped"
        self.group = 0
        self.slot = -1
        self.base_ms = 0          # position when the clock last started/stopped
        self.started = 0.0        # monotonic start while playing
        self.jumped = False       # jump while paused -> no rewind on the next play
        self.volume = 12
        self.remember = [(-1, 0)] * GROUPS
        self.upload = False
        self.rssi = -64

    # ---- files ----
    def _add(self, name, size, group=0, kbps=128, stream=False):
        f = {"slot": self.next_slot, "pos": len(self.files), "name": name, "size": size, "group": group,
             "kbps": 0 if stream else kbps, "dur_ms": 0 if stream else size * 8 // kbps, "stream": stream}
        self.next_slot += 1
        self.files.append(f)
        return f

    def _renumber(self):
        for i, f in enumerate(self.files):
            f["pos"] = i

    def _file(self, slot):
        return next((f for f in self.files if f["slot"] == slot), None)

    def _list(self, group):
        return [f for f in self.files if group == 0 or f["group"] == group]

    def free(self):
        return CAPACITY - sum(f["size"] for f in self.files)

    # ---- player clock ----
    def _stream(self):
        f = self._file(self.slot)
        return bool(f and f["stream"])

    def _radio(self):
        """Radio status of the current station, derived from the time since play (self.started)."""
        f = self._file(self.slot)
        e = time.monotonic() - self.started
        r = {"state": "idle", "title": "", "error": "", "underruns": 0, "buffer_kb": 0}
        if self.state != "playing":
            return r
        if "Secure" in f["name"]:
            r.update(state="error", error="https not supported yet")
        elif e < 1.5:
            r["state"] = "resolving" if e < 0.7 else "connecting"
        elif e < 3:
            r.update(state="head" if e < 2 else "buffering", buffer_kb=int((e - 1.5) * 20))
        elif "Flaky" in f["name"] and int(e / 10) % 2 == 1:
            r.update(state="retry", error="connection lost", buffer_kb=40 - int(e % 10) * 4)
        else:
            titles = ("Artist A - Song One", "Artist B - Ein sehr langer Titel mit <b>Markup</b> & Umlauten \u00e4\u00f6\u00fc",
                      "", "News at the top of the hour")
            r.update(state="playing", title=titles[int(e / 8) % len(titles)], buffer_kb=96 + random.randint(-8, 8),
                     underruns=int(e / 30))
        return r

    def _time(self):
        if self._stream():
            return 0
        if self.state == "playing":
            return self.base_ms + int((time.monotonic() - self.started) * 1000)
        return self.base_ms

    def _set_time(self, ms):
        self.base_ms = max(0, ms)
        self.started = time.monotonic()

    def _dur(self):
        f = self._file(self.slot)
        return f["dur_ms"] if f else 0

    def tick(self):
        if self.state == "playing" and not self._stream() and self._time() >= self._dur():
            lst = self._list(self.group)
            idx = next((i for i, f in enumerate(lst) if f["slot"] == self.slot), -1)
            if 0 <= idx < len(lst) - 1:
                self.slot = lst[idx + 1]["slot"]
                self._set_time(0)
            else:
                self.state = "stopped"
                self.slot = -1
                self._set_time(0)

    def _goto(self, n):
        lst = self._list(self.group)
        if not lst:
            return
        start = -1 if n > 0 else (0 if n == 0 else len(lst))
        idx = next((i for i, f in enumerate(lst) if f["slot"] == self.slot), start)
        idx = max(0, min(len(lst) - 1, idx + n))
        self.slot = lst[idx]["slot"]
        self._set_time(0)
        self.jumped = self.state == "paused"

    # ---- API ----
    def status(self):
        self.tick()
        self.rssi = max(-80, min(-50, self.rssi + random.choice((-1, 0, 0, 1))))
        f = self._file(self.slot)
        board = "no device" if self.no_board else {"playing": "streaming", "paused": "paused"}.get(self.state, "idle")
        st = {
            "device": "mp3pw", "serial": "PREVIEW", "uptime_s": int(time.monotonic() - self.t0), "host": "mp3player",
            "wifi": {"state": "connected", "ssid": "Preview", "mode": "static", "ip": "127.0.0.1", "rssi": self.rssi,
                     "fail": "", "connects": 1},
            "player": {"state": self.state, "group": self.group, "slot": f["slot"] if f else -1,
                       "pos": f["pos"] if f else -1, "name": f["name"] if f else "", "time_ms": self._time(),
                       "dur_ms": self._dur(), "volume_db": self.volume, "stream": bool(f and f["stream"])},
            "storage": {"fs": True, "files": len(self.files), "total_mb": CAPACITY // (1024 * 1024), "free_mb": self.free() // (1024 * 1024),
                        "upload": self.upload, "read_errors": 0},
            "board": {"state": board, "fw": "" if self.no_board else "MP3Player preview"},
        }
        if f and f["stream"]:
            st["player"]["radio"] = self._radio()
        return st

    def player(self, form):
        self.tick()
        self.cmds += 1
        if self.busy and self.cmds % self.busy == 0:
            return 409
        cmd = form.get("cmd", "")
        try:
            if cmd == "play":
                if self.no_board:
                    return 409
                if self.slot < 0:
                    self._goto(0)
                if self.slot < 0:
                    return 200
                if self.state == "paused" and not self.jumped:
                    self._set_time(self._time() - self.rewind * 1000)
                self.jumped = False
                self._set_time(self._time())
                self.state = "playing"
            elif cmd == "pause":
                if self.state == "playing":
                    self._set_time(self._time())
                    self.state = "paused"
                    self.jumped = False
            elif cmd == "stop":
                self.state = "stopped"
                self._set_time(0)
            elif cmd in ("next", "prev", "skip"):
                n = {"next": 1, "prev": -1}.get(cmd) or int(form["n"])
                if not -1000 <= n <= 1000:
                    return 400
                self._goto(n)
            elif cmd == "seek":
                s = int(form["s"])
                if self.slot < 0 or self._stream():
                    return 200   # no effect on stations
                self._set_time(min(self._time() + s * 1000, max(0, self._dur() - 1000)))
                self.jumped = self.state == "paused"
            elif cmd == "vol":
                db = int(form["db"])
                if not 0 <= db <= 60:
                    return 400
                self.volume = db
            elif cmd == "group":
                g = int(form["g"])
                if not 0 <= g < GROUPS:
                    return 400
                self.remember[self.group] = (self.slot, self._time())
                self.group = g
                slot, ms = self.remember[g]
                if self._file(slot) is None or (g and self._file(slot)["group"] != g):
                    lst = self._list(g)
                    slot, ms = (lst[0]["slot"], 0) if lst else (-1, 0)
                self.slot = slot
                self._set_time(ms)
                self.state = "paused" if slot >= 0 else "stopped"
            else:
                return 400
        except (KeyError, ValueError):
            return 400
        return 200

    def update(self, slot, form):
        f = self._file(slot)
        if f is None:
            return 404
        if not any(k in form for k in ("name", "group", "pos")):
            return 400
        try:
            if "name" in form:
                name = form["name"]
                if not name or "/" in name or len(name.encode()) > NAME_MAX:
                    return 400
                if any(o["name"] == name and o is not f for o in self.files):
                    return 409
            g = int(form["group"]) if "group" in form else None
            p = int(form["pos"]) if "pos" in form else None
        except ValueError:
            return 400
        if (g is not None and not 0 <= g < GROUPS) or (p is not None and not 0 <= p < len(self.files)):
            return 400
        if "name" in form:
            f["name"] = form["name"]
        if g is not None:
            f["group"] = g
        if p is not None:
            self.files.remove(f)
            self.files.insert(p, f)
            self._renumber()
        return 200

    def delete(self, slot):
        f = self._file(slot)
        if f is None:
            return 404
        if slot == self.slot:
            # current file: pause at the start of the next file of the group, else the previous one, else stop
            lst = self._list(self.group)
            idx = lst.index(f) if f in lst else -1
            nxt = lst[idx + 1] if 0 <= idx < len(lst) - 1 else (lst[idx - 1] if idx > 0 else None)
            self.slot = nxt["slot"] if nxt else -1
            self.state = "paused" if nxt else "stopped"
            self._set_time(0)
            self.jumped = True
        self.files.remove(f)
        self._renumber()
        return 204

    def groups_json(self):
        return {"rewind_s": self.rewind,
                "groups": [dict(id=i, **self.groups[i]) for i in range(1, GROUPS)]}

    def groups_post(self, form):
        try:
            if "rewind" in form:
                r = int(form["rewind"])
                if not 0 <= r <= 30:
                    return 400
                self.rewind = r
                return 200
            gid = int(form["id"])
            name, color = form.get("name", ""), form.get("color", "")
        except (KeyError, ValueError):
            return 400
        if not 1 <= gid < GROUPS or len(name.encode()) > GROUP_NAME_MAX:
            return 400
        if len(color) != 7 or color[0] != "#" or any(c not in "0123456789abcdefABCDEF" for c in color[1:]):
            return 400
        self.groups[gid] = {"name": name, "color": color.lower()}
        return 200


MOCK = None
RATE = 400


class Server(ThreadingHTTPServer):
    allow_reuse_address = os.name != "nt"   # on Windows the flag lets a second server bind the same port
    daemon_threads = True


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        if self.path != "/api/status":
            super().log_message(fmt, *args)

    def reply(self, status, body=b"", ctype="text/plain; charset=utf-8"):
        if isinstance(body, (dict, list)):
            body, ctype = json.dumps(body).encode(), "application/json"
        elif isinstance(body, str):
            body = body.encode()
        elif status != 204 and not body:
            body = {200: b"ok\n", 201: b"ok\n", 404: b"not found\n", 409: b"conflict\n",
                    507: b"storage full\n"}.get(status, b"error\n" if status >= 400 else b"")
        self.send_response(status)
        if status != 204:
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        if status != 204:
            self.wfile.write(body)

    def form(self):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n).decode("utf-8", "replace") if n else ""
        return {k: v[0] for k, v in parse_qs(raw, keep_blank_values=True).items()}

    def slot_arg(self):
        seg = self.path[len("/api/files/"):]
        return int(seg) if seg.isdigit() and len(seg) <= 5 else None

    def do_GET(self):
        if self.path in PAGES:
            name, ctype = PAGES[self.path]
            with open(os.path.join(WEB, name), "rb") as f:
                return self.reply(200, f.read(), ctype)
        with MOCK.lock:
            if self.path == "/api/status":
                return self.reply(200, MOCK.status())
            if self.path == "/api/files":
                return self.reply(200, MOCK.files)
            if self.path == "/api/groups":
                return self.reply(200, MOCK.groups_json())
        return self.reply(404)

    def do_POST(self):
        form = self.form()
        with MOCK.lock:
            if self.path == "/api/player":
                return self.reply(MOCK.player(form))
            if self.path == "/api/groups":
                return self.reply(MOCK.groups_post(form))
            if self.path.startswith("/api/files/") and self.slot_arg() is not None:
                return self.reply(MOCK.update(self.slot_arg(), form))
        return self.reply(404)

    def do_DELETE(self):
        with MOCK.lock:
            if self.path.startswith("/api/files/") and self.slot_arg() is not None:
                return self.reply(MOCK.delete(self.slot_arg()))
        return self.reply(404)

    def do_PUT(self):
        if not self.path.startswith("/api/files/"):
            return self.reply(404)
        name = unquote(self.path[len("/api/files/"):])
        length = self.headers.get("Content-Length")
        if length is None:
            self.close_connection = True
            return self.reply(411)
        length = int(length)
        with MOCK.lock:
            if not name or "/" in name or len(name.encode()) > NAME_MAX:
                st = 400
            elif MOCK.upload or any(f["name"] == name for f in MOCK.files):
                st = 409
            elif length > MOCK.free():
                st = 507
            else:
                st = 0
                MOCK.upload = True
        try:
            # read (and count) the body at the simulated speed, also for refused uploads
            left, t_start, body = length, time.monotonic(), b""
            while left > 0:
                chunk = self.rfile.read(min(left, 16384))
                if not chunk:
                    break
                left -= len(chunk)
                if len(body) <= 4096:
                    body += chunk
                if st == 0:
                    delay = (length - left) / (RATE * 1024.0) - (time.monotonic() - t_start)
                    if delay > 0:
                        time.sleep(delay)
        finally:
            if st == 0:
                with MOCK.lock:
                    MOCK.upload = False
        if left > 0:
            return   # client gone (cancelled)
        station = name.lower().endswith((".m3u", ".m3u8", ".pls"))
        if st == 0 and station:
            # the firmware checks for an http(s) line and at most 2 KB
            if length > 2048 or b"http://" not in body and b"https://" not in body:
                st = 415
        elif st == 0 and not name.lower().endswith(".mp3"):
            st = 415   # the board finds this while streaming; the mock decides by the name
        if st == 0:
            with MOCK.lock:
                MOCK._add(name, length, stream=station)
            st = 201
        self.reply(st)


def main():
    global MOCK, RATE
    ap = argparse.ArgumentParser(description="Local preview of the mp3-player-wifi web pages with a mock API.")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--no-board", action="store_true", help="simulate a missing MP3 board")
    ap.add_argument("--busy", type=int, default=0, metavar="N", help="every N-th player command answers 409")
    ap.add_argument("--rate", type=int, default=400, metavar="KBPS", help="upload speed in KB/s")
    a = ap.parse_args()
    MOCK = Mock(a.no_board, a.busy)
    RATE = max(1, a.rate)
    srv = Server(("127.0.0.1", a.port), Handler)
    print("preview: http://127.0.0.1:%d/  and  http://127.0.0.1:%d/admin  (Ctrl+C to stop)" % (a.port, a.port))
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    srv.server_close()


if __name__ == "__main__":
    main()
