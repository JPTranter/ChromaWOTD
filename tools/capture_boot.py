#!/usr/bin/env python3
"""Capture the next boot log while the device is deep-asleep.

The XIAO's USB CDC port only exists while the device is awake, so a monitor that expects a
persistent port misses every boot. This waits for the port, reads until it disappears, and
appends to a file, repeating until the deadline.

    python tools/capture_boot.py --out out/boot.log --minutes 30

Exit 0 if at least one boot was captured, 2 if the port never appeared.
"""

import argparse
import os
import sys
import time

import serial
import serial.tools.list_ports

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def wait_for_port(deadline, port_hint):
    while time.time() < deadline:
        ports = [p.device for p in serial.tools.list_ports.comports()]
        if port_hint:
            if port_hint in ports:
                return port_hint
        elif ports:
            return ports[0]
        time.sleep(2)
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="out/boot.log")
    ap.add_argument("--minutes", type=float, default=30)
    ap.add_argument("--port", default=None, help="COM name; default: first port that appears")
    a = ap.parse_args()

    out = os.path.join(ROOT, a.out) if not os.path.isabs(a.out) else a.out
    os.makedirs(os.path.dirname(out), exist_ok=True)
    deadline = time.time() + a.minutes * 60
    catches = 0

    while time.time() < deadline:
        port = wait_for_port(deadline, a.port)
        if not port:
            break
        print("port %s present" % port, flush=True)
        try:
            ser = serial.Serial(port, 115200, timeout=1)
        except Exception as e:
            print("open failed (%s) - retrying" % e, flush=True)
            time.sleep(2)
            continue
        catches += 1
        with open(out, "a", encoding="utf-8") as f:
            f.write("\n===== boot %s =====\n" % time.strftime("%Y-%m-%d %H:%M:%S"))
            while time.time() < deadline:
                try:
                    line = ser.readline().decode("utf-8", "replace")
                except Exception:
                    break  # the device slept and the CDC port vanished
                if line:
                    print(line.rstrip())
                    f.write(line)
                    f.flush()
            try:
                ser.close()
            except Exception:
                pass
        print("--- boot ended ---", flush=True)

    print("boots captured: %d -> %s" % (catches, out), flush=True)
    return 0 if catches else 2


if __name__ == "__main__":
    sys.exit(main())
