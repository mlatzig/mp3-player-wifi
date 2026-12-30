#!/usr/bin/env python3
"""Sets the WiFi name and password on the board via the setup console (USB-CDC), then saves and restarts.

The credentials are read from a local file that is NOT under version control:

    tools/wifi.local.txt      line 1: SSID, line 2: password (empty line or missing = open network)

Usage:
    py tools/set_wifi.py --serial <board serial> [--file tools/wifi.local.txt]

The password is masked in everything this script prints.
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_FILE = os.path.join(HERE, "wifi.local.txt")


def read_credentials(path):
    try:
        with open(path, encoding="utf-8") as f:
            lines = f.read().splitlines()
    except FileNotFoundError:
        sys.exit(f"error: {path} not found - create it with the SSID in line 1 and the password in line 2")
    ssid = lines[0] if lines else ""
    password = lines[1] if len(lines) > 1 else ""
    if not ssid:
        sys.exit(f"error: no SSID in line 1 of {path}")
    return ssid, password


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--serial", required=True, help="serial number of the board (see console.py)")
    ap.add_argument("--file", default=DEFAULT_FILE, help="credentials file (default tools/wifi.local.txt)")
    args = ap.parse_args()

    ssid, password = read_credentials(args.file)
    cmd = [sys.executable, os.path.join(HERE, "console.py"), "setup", "--serial", args.serial,
           f"W {ssid}", f"P {password}" if password else "P", "C", "X"]
    res = subprocess.run(cmd, capture_output=True)
    # console.py prints CR LF lines; drop the CRs so Windows does not show every line twice
    text = (res.stdout + res.stderr).decode("utf-8", errors="replace").replace("\r", "")
    if password:
        text = text.replace(password, "*" * len(password))
    print(text, end="")
    return res.returncode


if __name__ == "__main__":
    sys.exit(main())
