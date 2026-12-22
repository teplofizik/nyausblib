#!/usr/bin/env python3
"""
Probe a real AVR target through the nyausb AVRISP mkII GPIO firmware
(tests/hardware/esp32s3/avrisp_hw, VID:PID 1209:0007).

Non-destructive: enters ISP mode, reads signature, fuses and the first bytes
of flash, then leaves ISP mode. Does not erase or program the target.

Usage:
  python avrisp_probe.py --vid 0x1209 --pid 0x0007
"""

import argparse
import sys

try:
    import usb.core
except ImportError as exc:  # pragma: no cover - depends on environment
    print("pyusb is required: pip install pyusb", file=sys.stderr)
    raise SystemExit(2) from exc

from avrisp_smoke import (
    Avrisp,
    CMD_ENTER_PROGMODE_ISP,
    CMD_LEAVE_PROGMODE_ISP,
    CMD_LOAD_ADDRESS,
    CMD_READ_FLASH_ISP,
    CMD_READ_SIGNATURE_ISP,
    ST_OK,
)

CMD_READ_FUSE_ISP = 0x18


def read_sig(dev, idx):
    # Classic AVR (ATmega328P etc.): READ SIGNATURE BYTE is
    # 0x30 0x00 <address> 0x00; the signature byte is returned on the
    # 4th SPI byte (RetByte = 4).
    r = dev.command([CMD_READ_SIGNATURE_ISP, 4, 0x30, 0x00, idx, 0x00], 4)
    if len(r) != 4 or r[1] != ST_OK or r[3] != ST_OK:
        raise RuntimeError("READ_SIGNATURE failed: %s" % r.hex(" "))
    return r[2]


def read_fuse(dev, tx0, tx1):
    r = dev.command([CMD_READ_FUSE_ISP, 4, tx0, tx1, 0x00, 0x00], 4)
    if len(r) != 4 or r[1] != ST_OK or r[3] != ST_OK:
        raise RuntimeError("READ_FUSE failed: %s" % r.hex(" "))
    return r[2]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--vid", type=lambda x: int(x, 0), default=0x1209)
    parser.add_argument("--pid", type=lambda x: int(x, 0), default=0x0007)
    parser.add_argument("--timeout", type=int, default=2000)
    args = parser.parse_args()

    try:
        dev = Avrisp(args.vid, args.pid, args.timeout)
    except Exception as exc:
        print("error: %s" % exc, file=sys.stderr)
        return 1

    try:
        r = dev.command([0x01], 13)
        print("SIGN_ON:", r.hex(" "))

        enter = [CMD_ENTER_PROGMODE_ISP, 10, 1, 2, 2, 0, 0, 0,
                 0xAC, 0x53, 0x00, 0x00]
        r = dev.command(enter, 2)
        if r[1] != ST_OK:
            print("ENTER_PROGMODE_ISP failed: %s" % r.hex(" "))
            return 1

        sig = [read_sig(dev, i) for i in range(3)]
        print("signature: %02X %02X %02X" % tuple(sig))

        lfuse = read_fuse(dev, 0x50, 0x00)
        hfuse = read_fuse(dev, 0x58, 0x08)
        efuse = read_fuse(dev, 0x50, 0x08)
        print("fuses: low=%02X high=%02X ext=%02X" % (lfuse, hfuse, efuse))

        r = dev.command([CMD_LOAD_ADDRESS, 0, 0, 0, 0], 2)
        if r[1] != ST_OK:
            raise RuntimeError("LOAD_ADDRESS failed: %s" % r.hex(" "))
        r = dev.command([CMD_READ_FLASH_ISP, 0x00, 0x20, 0x20], 35)
        if r[1] != ST_OK or r[-1] != ST_OK:
            raise RuntimeError("READ_FLASH failed: %s" % r.hex(" "))
        print("flash[0:32]:", r[2:34].hex(" "))

        r = dev.command([CMD_LEAVE_PROGMODE_ISP, 2, 2], 2)
        print("LEAVE_PROGMODE_ISP:", r.hex(" "))

        if sig == [0x1E, 0x95, 0x0F]:
            print("TARGET ATmega328P DETECTED")
        elif sig == [0x1E, 0x94, 0x06]:
            print("TARGET ATmega168 DETECTED")
        elif all(b == 0xFF for b in sig):
            print("NO TARGET RESPONSE (MISO stuck high / check wiring)")
            return 2
        else:
            print("UNKNOWN SIGNATURE")
        return 0
    except Exception as exc:  # noqa: BLE001
        print("error: %s" % exc, file=sys.stderr)
        try:
            dev.command([CMD_LEAVE_PROGMODE_ISP, 2, 2], 2)
        except Exception:
            pass
        return 1
    finally:
        dev.close()


if __name__ == "__main__":
    sys.exit(main())
