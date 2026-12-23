#!/usr/bin/env python3
"""
nyausb USBasp / TPI hardware smoke test (vendor control requests over EP0).

Works without a connected AVR target: checks enumeration data, capabilities,
ISP control requests, OUT data stages and TPI control requests. Some checks
(ENABLEPROG return value, TRANSMIT/read data) depend on the target and are
informational.

Usage:
  python usbasp_smoke.py --vid 0x16C0 --pid 0x05DC
"""

import argparse
import sys
import time

try:
    import usb.core
    import usb.util
except ImportError as exc:  # pragma: no cover - depends on environment
    print("pyusb is required: pip install pyusb", file=sys.stderr)
    raise SystemExit(2) from exc

RT_VENDOR_OUT = 0x40
RT_VENDOR_IN = 0xC0

UF_CONNECT = 1
UF_DISCONNECT = 2
UF_TRANSMIT = 3
UF_READFLASH = 4
UF_ENABLEPROG = 5
UF_WRITEFLASH = 6
UF_READEEPROM = 7
UF_WRITEEEPROM = 8
UF_SETLONGADDRESS = 9
UF_SETISPSCK = 10
UF_TPI_CONNECT = 11
UF_TPI_DISCONNECT = 12
UF_TPI_RAWREAD = 13
UF_TPI_RAWWRITE = 14
UF_TPI_READBLOCK = 15
UF_TPI_WRITEBLOCK = 16
UF_GETCAPABILITIES = 127


class Usbasp:
    def __init__(self, vid, pid, timeout_ms, product=None):
        dev = None
        for cand in usb.core.find(find_all=True, idVendor=vid, idProduct=pid):
            if product is None:
                dev = cand
                break
            try:
                if cand.product == product:
                    dev = cand
                    break
            except usb.core.USBError:
                pass
        if dev is None:
            raise RuntimeError("device %04x:%04x not found" % (vid, pid))
        self.dev = dev
        self.timeout = timeout_ms
        try:
            dev.set_configuration()
        except usb.core.USBError:
            pass
        try:
            usb.util.claim_interface(dev, 0)
        except usb.core.USBError:
            pass

    def close(self):
        try:
            usb.util.release_interface(self.dev, 0)
        except usb.core.USBError:
            pass
        usb.util.dispose_resources(self.dev)

    def ctrl_in(self, cmd, wval=0, widx=0, wlen=4):
        r = self.dev.ctrl_transfer(RT_VENDOR_IN, cmd, wval & 0xFFFF,
                                   widx & 0xFFFF, wlen, self.timeout)
        return bytes(r)

    def ctrl_out(self, cmd, wval, widx, data):
        return self.dev.ctrl_transfer(RT_VENDOR_OUT, cmd, wval & 0xFFFF,
                                      widx & 0xFFFF, bytes(data), self.timeout)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--vid", type=lambda x: int(x, 0), default=0x16C0)
    parser.add_argument("--pid", type=lambda x: int(x, 0), default=0x05DC)
    parser.add_argument("--timeout", type=int, default=5000,
                        help="USB control transfer timeout in ms")
    args = parser.parse_args()

    try:
        dev = Usbasp(args.vid, args.pid, args.timeout)
    except Exception as exc:
        print("error: %s" % exc, file=sys.stderr)
        return 1

    failures = 0

    def check(name, cond, detail=""):
        nonlocal failures
        if cond:
            print("PASS %s%s" % (name, (" " + detail) if detail else ""))
        else:
            failures += 1
            print("FAIL %s%s" % (name, (" " + detail) if detail else ""))

    try:
        # --- enumeration strings (avrdude matches manufacturer/product) ----
        try:
            man = dev.dev.manufacturer
            prod = dev.dev.product
            ser = dev.dev.serial_number
        except usb.core.USBError as exc:
            man = prod = ser = None
            check("descriptor_strings", False, str(exc))
        else:
            check("manufacturer", man == "www.fischl.de", repr(man))
            check("product", prod == "USBasp", repr(prod))
            check("serial", ser == "ESP32S3-USBASP", repr(ser))

        # --- capabilities / parameters -------------------------------------
        r = dev.ctrl_in(UF_GETCAPABILITIES, 0, 0, 4)
        caps = int.from_bytes(r, "little") if len(r) == 4 else 0
        check("get_capabilities", len(r) == 4 and (caps & 1) != 0,
              "caps=0x%08x" % caps)

        r = dev.ctrl_in(UF_SETISPSCK, 0, 0, 4)  # auto SCK
        check("set_isp_sck", r == b"\x00", r.hex(" "))

        # --- ISP connection and requests -----------------------------------
        r = dev.ctrl_in(UF_CONNECT, 0, 0, 4)
        check("connect", len(r) == 0, "len=%d" % len(r))

        # TRANSMIT: 4 raw ISP bytes in wValue/wIndex; no target -> 0xFFs.
        r = dev.ctrl_in(UF_TRANSMIT, 0x53AC, 0x0000, 4)
        check("transmit", len(r) == 4, r.hex(" "))

        r = dev.ctrl_in(UF_SETLONGADDRESS, 0x0000, 0x0000, 4)
        check("set_long_address", len(r) == 0, "len=%d" % len(r))

        r = dev.ctrl_in(UF_READFLASH, 0x0000, 0x0000, 4)
        check("read_flash_4", len(r) == 4, r.hex(" "))

        r = dev.ctrl_in(UF_READEEPROM, 0x0000, 0x0000, 4)
        check("read_eeprom_4", len(r) == 4, r.hex(" "))

        # OUT data stages: 2-byte non-paged flash write and 1-byte EEPROM.
        r = dev.ctrl_in(UF_SETLONGADDRESS, 0, 0, 4)
        check("set_long_address_out", len(r) == 0, "len=%d" % len(r))
        n = dev.ctrl_out(UF_WRITEFLASH, 0x0000, 0x0000, bytes([0xAA, 0x55]))
        check("write_flash_out2", n == 2, "n=%d" % n)
        n = dev.ctrl_out(UF_WRITEEEPROM, 0x0010, 0x0000, bytes([0x5A]))
        check("write_eeprom_out1", n == 1, "n=%d" % n)

        # ENABLEPROG: without a target the firmware auto-slows SCK and
        # finally returns 1 (0 means a target answered).
        t0 = time.time()
        r = dev.ctrl_in(UF_ENABLEPROG, 0, 0, 4)
        check("enable_prog", len(r) == 1 and r[0] in (0, 1),
              "result=%d %.2fs" % (r[0] if r else -1, time.time() - t0))

        r = dev.ctrl_in(UF_DISCONNECT, 0, 0, 4)
        check("disconnect", len(r) == 0, "len=%d" % len(r))

        # --- TPI requests ---------------------------------------------------
        r = dev.ctrl_in(UF_TPI_CONNECT, 5, 0, 4)
        check("tpi_connect", len(r) == 0, "len=%d" % len(r))

        r = dev.ctrl_in(UF_TPI_RAWWRITE, 0x10, 0, 4)
        check("tpi_rawwrite", len(r) == 0, "len=%d" % len(r))

        r = dev.ctrl_in(UF_TPI_RAWREAD, 0, 0, 4)
        check("tpi_rawread", len(r) == 1, r.hex(" "))

        r = dev.ctrl_in(UF_TPI_READBLOCK, 0x0000, 0, 8)
        check("tpi_readblock_8", len(r) == 8, r.hex(" "))

        n = dev.ctrl_out(UF_TPI_WRITEBLOCK, 0x0000, 0, bytes([1, 2, 3, 4]))
        check("tpi_writeblock_4", n == 4, "n=%d" % n)

        r = dev.ctrl_in(UF_TPI_DISCONNECT, 0, 0, 4)
        check("tpi_disconnect", len(r) == 0, "len=%d" % len(r))
    except Exception as exc:  # noqa: BLE001 - smoke test reports any failure
        failures += 1
        print("FAIL exception: %s" % exc)
    finally:
        dev.close()

    if failures:
        print("%d failure(s)" % failures)
        return 1
    print("USBASP TEST PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
