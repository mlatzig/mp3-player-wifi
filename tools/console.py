#!/usr/bin/env python3
"""Console helper for the mp3pw firmware (needs Python 3 + pyserial).

  py tools/console.py port --serial <SERIAL>
  py tools/console.py setup (--serial <SERIAL> | --port COMx) [--baud 115200] <line> [<line> ...]
"""
import argparse
import re
import subprocess
import sys
import time

try:
    import serial as serial_mod  # pyserial
except ImportError:
    serial_mod = None

PS_CMD = (
    "Get-PnpDevice -PresentOnly -Class Ports | ForEach-Object { "
    "$p = (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName DEVPKEY_Device_Parent).Data; "
    '"$($_.FriendlyName)|$p" }'
)
PORT_ERRORS = (OSError,) if serial_mod is None else (serial_mod.SerialException, OSError)


def decode_ps(data):
    for enc in ("oem", "mbcs", "utf-8"):
        try:
            return data.decode(enc, errors="replace")
        except LookupError:
            continue
    return data.decode("latin-1", errors="replace")


def find_port(serial):
    """Return the COM port name whose parent device instance ends with the serial. Opens no port."""
    try:
        res = subprocess.run(["powershell", "-NoProfile", "-Command", PS_CMD], capture_output=True, timeout=20)
    except (OSError, subprocess.SubprocessError) as e:
        print("error: cannot query the Windows device list (%s)" % e, file=sys.stderr)
        sys.exit(1)
    want = "\\" + serial.lower()
    for line in decode_ps(res.stdout).splitlines():
        line = line.strip()
        if "|" not in line:
            continue
        name, parent = line.rsplit("|", 1)
        if parent.strip().lower().endswith(want):
            m = re.search(r"\((COM\d+)\)", name)
            if m:
                return m.group(1)
    return None


def resolve(args):
    if args.port:
        return args.port
    port = find_port(args.serial)
    if port is None:
        print("error: no COM port found for serial %s" % args.serial, file=sys.stderr)
        sys.exit(1)
    return port


def read_until(ser, marker, timeout):
    """Read until marker is seen or timeout; returns the decoded text. A vanished port ends the read."""
    buf = b""
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        try:
            data = ser.read(256)
        except PORT_ERRORS:
            break
        if data:
            buf += data
            if marker in buf:
                break
    return buf.decode("utf-8", errors="replace")


def cmd_port(args):
    port = find_port(args.serial)
    if port is None:
        print("error: serial %s not found" % args.serial, file=sys.stderr)
        return 1
    print(port)
    return 0


def cmd_setup(args):
    if serial_mod is None:
        print("error: pyserial is not installed (py -m pip install pyserial)", file=sys.stderr)
        return 1
    port = resolve(args)
    try:
        ser = serial_mod.Serial(port, args.baud, timeout=0.05)
    except PORT_ERRORS as e:
        print("error: cannot open %s (%s)" % (port, e), file=sys.stderr)
        return 1
    try:
        time.sleep(0.3)
        try:
            ser.reset_input_buffer()
            ser.write(b"\x1b\r")   # ESC enters setup; the CR makes a board already in setup answer with a prompt
        except PORT_ERRORS as e:
            print("error: %s: %s" % (port, e), file=sys.stderr)
            return 1
        text = read_until(ser, b"> ", 3.0)
        print(text, end="")
        if "> " not in text:
            print("\nerror: no setup prompt", file=sys.stderr)
            return 1
        for line in args.lines:
            try:
                ser.write(line.encode("ascii", errors="replace") + b"\r")
            except PORT_ERRORS as e:
                print("\nerror: %s: %s" % (port, e), file=sys.stderr)
                return 1
            cmd = line.strip().upper()
            if cmd == "X":
                ans = read_until(ser, b"\0", 1.0)   # the port vanishes when the board restarts
                print(ans, end="")
                if "Error: saving failed" in ans or "Saving and restarting" not in ans:
                    print("\nerror: settings were not saved", file=sys.stderr)
                    return 1
                return 0
            if cmd == "Q":
                print(read_until(ser, b"\0", 1.0), end="")
                return 0
            ans = read_until(ser, b"> ", 3.0)
            print(ans, end="")
            if "> " not in ans:
                print("\nwarning: no prompt after '%s'" % line, file=sys.stderr)
                return 1
        try:
            ser.write(b"Q\r")
        except PORT_ERRORS:
            pass
        print(read_until(ser, b"\0", 1.0), end="")
        return 0
    finally:
        try:
            ser.close()
        except PORT_ERRORS:
            pass


def main():
    ap = argparse.ArgumentParser(description="mp3pw console helper")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("port", help="print the COM port of the Pico USB-CDC with this serial")
    p.add_argument("--serial", required=True)
    p.set_defaults(fn=cmd_port)
    s = sub.add_parser("setup", help="enter setup mode and send lines")
    g = s.add_mutually_exclusive_group(required=True)
    g.add_argument("--serial")
    g.add_argument("--port")
    s.add_argument("--baud", type=int, default=115200)
    s.add_argument("lines", nargs="+", metavar="line")
    s.set_defaults(fn=cmd_setup)
    args = ap.parse_args()
    sys.exit(args.fn(args))


if __name__ == "__main__":
    main()
