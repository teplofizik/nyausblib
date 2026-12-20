#!/usr/bin/env python3
"""
Flash an ATmega32U4 board (Arduino Pro Micro / Arduino Micro) via the
Caterina/LUFA USB bootloader (avr109).

Typical use with PlatformIO's bundled Python, avrdude and avr-gcc packages:

  python upload.py --hex %LOCALAPPDATA%/Temp/nyausb-avr-cdc-build/nyausb_atmega32u4_cdc_acm.hex

The script touches the application serial port (CDC firmware) at 1200 baud,
or sends vendor request 0x0A to the conformance firmware (1209:0002), if the
bootloader port is not already present. It then waits for the bootloader
(VID 0x2341, PID 0x0037 for Arduino Micro/Pro Micro) and runs avrdude avr109.
"""

import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

try:
    import serial
    import serial.tools.list_ports
except ImportError as exc:  # pragma: no cover
    print("pyserial is required: pip install pyserial", file=sys.stderr)
    raise SystemExit(2) from exc


BOOTLOADER_VIDS_PIDS = [(0x2341, 0x0037), (0x1B4F, 0x9205), (0x1B4F, 0x9206)]
APP_VIDS_PIDS = [(0x2341, 0x8037), (0x1209, 0x0001), (0x1209, 0x0002)]


def find_port(vid_pids):
    for port in serial.tools.list_ports.comports():
        if (port.vid, port.pid) in vid_pids:
            return port.device
    return None


def default_avrdude():
    candidates = []
    local = os.environ.get("LOCALAPPDATA")
    if local:
        candidates.append(Path(local) / ".." / ".platformio")
    home = Path.home()
    candidates.append(home / ".platformio" / "packages" / "tool-avrdude")
    candidates.append(Path.home() / ".platformio" / "packages" / "tool-avrdude")
    for base in candidates:
        exe = base / "avrdude.exe"
        conf = base / "avrdude.conf"
        if exe.exists() and conf.exists():
            return exe, conf
    return Path("avrdude"), None


def touch_1200(port):
    ser = serial.Serial(port, 1200, timeout=0.2)
    ser.dtr = True
    time.sleep(0.1)
    ser.dtr = False
    ser.rts = False
    time.sleep(0.1)
    ser.close()


def request_bootloader_usb():
    """Ask conformance firmware (vendor request 0x0A) to enter the bootloader."""
    libusb_dir = (Path.home() / ".platformio" / "penv" / "Lib" / "site-packages" /
                  "libusb" / "_platform" / "windows" / "x86_64")
    if libusb_dir.exists():
        os.environ["PATH"] = str(libusb_dir) + os.pathsep + os.environ.get("PATH", "")
        try:
            os.add_dll_directory(str(libusb_dir))
        except (AttributeError, OSError):
            pass
    try:
        import usb.core
    except Exception:
        return False

    requested = False
    for pid in (0x0002, 0x0001):
        dev = usb.core.find(idVendor=0x1209, idProduct=pid)
        if dev is None:
            continue
        try:
            dev.ctrl_transfer(0x41, 0x0A, 0, 0, None, timeout=300)
        except Exception:
            # The firmware may watchdog-reset before the status stage ends.
            pass
        requested = True
    return requested


def wait_bootloader(timeout):
    deadline = time.time() + timeout
    while True:
        port = find_port(BOOTLOADER_VIDS_PIDS)
        if port is not None or time.time() >= deadline:
            return port
        time.sleep(0.05)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--hex", required=True, help="Intel HEX firmware image")
    parser.add_argument("--port", help="application serial port for 1200 bps touch")
    parser.add_argument("--avrdude", help="path to avrdude")
    parser.add_argument("--conf", help="path to avrdude.conf")
    parser.add_argument("--baud", type=int, default=57600)
    parser.add_argument("--no-touch", action="store_true",
                        help="board is already in the bootloader")
    parser.add_argument("--wait", type=float, default=0.0,
                        help="seconds to wait for the bootloader port (e.g. after reset)")
    args = parser.parse_args()

    exe, conf = default_avrdude()
    if args.avrdude:
        exe = Path(args.avrdude)
    if args.conf:
        conf = Path(args.conf)

    boot_port = find_port(BOOTLOADER_VIDS_PIDS)
    if boot_port is None and not args.no_touch:
        app_port = args.port or find_port(APP_VIDS_PIDS)
        if app_port is not None:
            print("Touching %s at 1200 bps..." % app_port)
            touch_1200(app_port)
            boot_port = wait_bootloader(1.5)
        if boot_port is None:
            if request_bootloader_usb():
                print("Requested bootloader via vendor request 0x0A...")
                boot_port = wait_bootloader(3.0)
        if boot_port is None and app_port is None:
            print("Application/bootloader port not found; pass --port or reset the board",
                  file=sys.stderr)
            # fall through to --wait if requested
    if boot_port is None and args.wait > 0.0:
        boot_port = wait_bootloader(args.wait)
    if boot_port is None:
        print("Bootloader port not found (press reset and retry, or pass --no-touch)",
              file=sys.stderr)
        return 3
    print("Bootloader on %s" % boot_port)

    cmd = [str(exe), "-c", "avr109", "-p", "atmega32u4", "-P", boot_port,
           "-b", str(args.baud), "-D"]
    if conf is not None:
        cmd += ["-C", str(conf)]
    cmd += ["-U", "flash:w:%s:i" % args.hex]
    print("Running:", " ".join(cmd))
    return subprocess.call(cmd)


if __name__ == "__main__":
    raise SystemExit(main())
