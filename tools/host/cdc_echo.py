#!/usr/bin/env python3
"""
nyausb CDC-ACM echo hardware smoke test.

Talks to a CDC-ACM echo firmware (tests/hardware/<soc>/cdc_acm) through the
OS serial driver (usbser.sys on Windows, cdc_acm on Linux) and checks that
every byte is echoed back unchanged. This is the hardware counterpart of the
host test tests/host/test_cdc_acm.c.

Usage:
  python cdc_echo.py --port COM50
  python cdc_echo.py --vid 0x1209 --pid 0x0001
  python cdc_echo.py --vid 0x1209 --pid 0x0001 --sizes 13,64,100,300,1024
"""

import argparse
import sys
import time

try:
    import serial
    import serial.tools.list_ports
except ImportError as exc:  # pragma: no cover - depends on environment
    print("pyserial is required: pip install pyserial", file=sys.stderr)
    raise SystemExit(2) from exc


def pattern_bytes(n):
    return bytes(((i * 17 + 0x3C) & 0xFF) for i in range(n))


def find_port(vid, pid):
    for port in serial.tools.list_ports.comports():
        if port.vid == vid and port.pid == pid:
            return port.device
    raise SystemExit(
        "CDC device %04x:%04x not found" % (vid, pid))


def exchange(ser, data, timeout):
    ser.reset_input_buffer()
    off = 0
    got = bytearray()
    deadline = time.time() + timeout

    while off < len(data) or len(got) < len(data):
        if off < len(data):
            chunk = data[off:off + 64]
            written = ser.write(chunk)
            if written:
                off += written
        if len(got) < len(data) and time.time() < deadline:
            need = len(data) - len(got)
            chunk = ser.read(min(need, 64))
            if chunk:
                got.extend(chunk)
                deadline = time.time() + timeout
        if time.time() >= deadline and len(got) < len(data):
            break
        if off >= len(data) and not ser.in_waiting and len(got) < len(data):
            time.sleep(0.005)
    return bytes(got)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="serial port, e.g. COM50 or /dev/ttyACM0")
    parser.add_argument("--vid", type=lambda x: int(x, 0), default=0x1209,
                        help="USB VID used when --port is omitted (default 0x1209)")
    parser.add_argument("--pid", type=lambda x: int(x, 0), default=0x0001,
                        help="USB PID used when --port is omitted (default 0x0001)")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--timeout", type=float, default=3.0,
                        help="per-exchange idle timeout in seconds")
    parser.add_argument("--sizes", default="13,64,100,300",
                        help="comma-separated payload sizes")
    args = parser.parse_args()

    port = args.port or find_port(args.vid, args.pid)
    sizes = [int(s, 0) for s in args.sizes.split(",") if s]
    failures = 0

    with serial.Serial(port, args.baud, timeout=0.05, write_timeout=1.0) as ser:
        ser.dtr = True
        ser.rts = True
        time.sleep(0.2)
        getattr(ser, "reset_input_buffer", lambda: ser.flushInput())()
        for size in sizes:
            payload = pattern_bytes(size)
            got = exchange(ser, payload, args.timeout)
            ok = got == payload
            if not ok:
                failures += 1
            print("%s cdc_echo_%d (got %d byte(s))" %
                  ("PASS" if ok else "FAIL", size, len(got)))

    print("\n%d size(s), %d failure(s)" % (len(sizes), failures))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
