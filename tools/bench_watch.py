#!/usr/bin/env python3
"""Watch the device on the bench WITHOUT perturbing it.

Why this exists: `pio device monitor` asserts DTR/RTS when it attaches, which
**resets the ESP32-S3**. A retry-loop of monitor attaches therefore reboots the
board every cycle and manufactures a ~14 s "wake storm" that looks exactly like a
firmware bug (see LESSONS §34). Every wake/sleep question on this board needs one
of the two observation modes below instead.

Modes
-----
  --presence   Poll whether the serial port exists, without ever opening it. The
               ESP32-S3's native USB Serial/JTAG lives in the digital power
               domain, so the port VANISHES in deep sleep and reappears on wake.
               Port-presence polling is therefore a complete, non-invasive
               wake/sleep trace — and a period repeated every few seconds is a
               genuine wake storm, not a monitoring artifact.

  --capture    Wait for the port to appear (i.e. for the device to wake), then
               open it with DTR/RTS DEASSERTED and print what the firmware emits
               ("wake cause: 3 (button)", the sync log, "awake-status: ...").

Usage
-----
    python tools/bench_watch.py --presence --seconds 90
    python tools/bench_watch.py --capture --seconds 150   # then press a button
    python tools/bench_watch.py --port COM13 --capture

Requires pyserial (pip install pyserial).
"""

import argparse
import datetime
import sys
import time

# The device's USB identity (ESP32-S3 native USB Serial/JTAG). Auto-detection matches
# on this, NOT on a remembered COM number: Windows assigns a different port name on a
# different machine or after a USB re-enumeration, and a stale hardcoded "COM13" makes
# both modes wait forever while the board sits on COM4. That happened: a 300 s capture
# window expired on "COM13 never appeared" while the board was up as COM4 the whole time.
DEVICE_USB_ID = "303A:1001"


def now():
    return datetime.datetime.now().strftime("%H:%M:%S")


def serial_ports():
    """[(device, hwid)] for ports that exist RIGHT NOW. Never opens one."""
    from serial.tools import list_ports

    return [(p.device, p.hwid or "") for p in list_ports.comports()]


def present(port=None):
    """True when the observed port exists. Never opens it, so the board is not reset.

    `port=None` means "any ESP32-S3 native-USB port", which is the useful default: the
    port name is not knowable while the device is asleep, and it can change between
    sessions.
    """
    ports = serial_ports()
    if port:
        return any(device == port for device, _ in ports)
    return any(DEVICE_USB_ID.lower() in hwid.lower() for _, hwid in ports)


def device_port():
    """The ESP32-S3 port name if one is present now, else None."""
    for device, hwid in serial_ports():
        if DEVICE_USB_ID.lower() in hwid.lower():
            return device
    return None


def mode_presence(port, seconds):
    label = port or f"any ESP32-S3 USB port (VID {DEVICE_USB_ID})"
    print(
        f"watching {label} presence for {seconds:.0f}s "
        f"(never opening the port; no DTR/RTS, no reset)"
    )
    print("  the port is ABSENT while the device deep-sleeps and PRESENT while awake\n")
    start = time.time()
    last = None
    changes = 0
    while time.time() - start < seconds:
        state = present(port)
        if state != last:
            changes += 1
            print(f"  {now()}  -> {'PRESENT (awake)' if state else 'ABSENT (asleep)'}", flush=True)
            last = state
        time.sleep(1)
    print(f"\nstate changes in {seconds:.0f}s: {changes}")
    if changes > 2:
        print(
            "VERDICT: cycling repeatedly - genuine wake storm (or a monitor loop, "
            "but this mode never opens the port, so it is the firmware)"
        )
        return 1
    print("VERDICT: stable - the device slept and stayed asleep (or stayed awake)")
    return 0


def mode_capture(port, seconds):
    import serial

    label = port or f"an ESP32-S3 USB port (VID {DEVICE_USB_ID})"
    print(f"waiting for {label} to appear (device asleep)... {now()}")
    start = time.time()
    while time.time() - start < seconds and not present(port):
        time.sleep(0.2)
    if not present(port):
        print(f"  {label} never appeared within {seconds:.0f}s")
        return 1
    if not port:
        # Attach to whatever name Windows actually gave it this time.
        port = device_port()
        if not port:
            print("  a port appeared but it is not the ESP32-S3; pass --port COMx")
            return 1
    print(f"  {now()}  {port} APPEARED - device woke; attaching (DTR/RTS deasserted)\n")

    ser = serial.Serial()
    ser.port = port
    ser.baudrate = 115200
    ser.dtr = False  # set BEFORE open: avoids the reset-on-attach
    ser.rts = False
    ser.timeout = 1
    ser.open()
    ser.dtr = False
    ser.rts = False

    saw_button = False
    lines = 0
    while time.time() - start < seconds:
        try:
            raw = ser.readline()
        except Exception as exc:  # port vanishes when it sleeps
            print(f"  [{now()}] port closed ({type(exc).__name__}) - device slept")
            break
        if not raw:
            continue
        text = raw.decode("utf-8", "replace").rstrip()
        lines += 1
        print(f"  {now()} {text}")
        if "wake cause: 3" in text or "wake cause: 3 (button)" in text:
            saw_button = True
    try:
        ser.close()
    except Exception:
        pass

    print()
    if saw_button:
        print("VERDICT: button wake confirmed (wake_cause=3 / EXT1)")
        return 0
    if lines:
        print(f"VERDICT: captured {lines} line(s); no button wake seen in this window")
        return 0
    print("VERDICT: no output captured")
    return 1


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--port",
        default=None,
        help=f"serial port (default: auto-detect the ESP32-S3 USB port, VID {DEVICE_USB_ID})",
    )
    parser.add_argument(
        "--seconds", type=float, default=90.0, help="observation window (default 90)"
    )
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--presence", action="store_true", help="poll port presence (no reset)")
    group.add_argument(
        "--capture", action="store_true", help="wait for wake, then read the boot log"
    )
    args = parser.parse_args()

    try:
        import serial  # noqa: F401
    except ImportError:
        print("ERROR: pyserial not installed (pip install pyserial)")
        return 2

    # Port resolution is deliberately NOT a startup requirement: while the device
    # deep-sleeps its port does not exist, and this tool exists to observe precisely
    # that state. With no --port the modes watch for ANY ESP32-S3 native-USB port
    # (matched by VID, not by a remembered COM number) and attach to the name Windows
    # gives it at that moment.
    if not args.port:
        found = device_port()
        if found:
            print(f"using detected ESP32-S3 port {found}")
        else:
            print(
                "no ESP32-S3 port present yet (the device is asleep - that is expected); "
                f"waiting for VID {DEVICE_USB_ID}. Pass --port COMx to name a different one."
            )

    if args.presence:
        return mode_presence(args.port, args.seconds)
    return mode_capture(args.port, args.seconds)


if __name__ == "__main__":
    sys.exit(main())
