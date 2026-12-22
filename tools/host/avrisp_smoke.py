#!/usr/bin/env python3
"""
nyausb AVRISP mkII (V2 protocol) hardware smoke test over bulk endpoints.

Works with the nyausb ESP32-S3/STM32/CH32/WCH/AVR avrisp test firmware
(VID:PID 1209:0007). The firmware's ISP callbacks emulate a small AVR target
(signature 1E 95 0F, 2 KiB flash, 256 B EEPROM, chip erase, busy polling), so
no real AVR chip is required.

Usage:
  python avrisp_smoke.py --vid 0x1209 --pid 0x0007
"""

import argparse
import sys

try:
    import usb.core
    import usb.util
except ImportError as exc:  # pragma: no cover - depends on environment
    print("pyusb is required: pip install pyusb", file=sys.stderr)
    raise SystemExit(2) from exc

PACKET = 64
CMD_SIGN_ON = 0x01
CMD_SET_PARAMETER = 0x02
CMD_GET_PARAMETER = 0x03
CMD_LOAD_ADDRESS = 0x06
CMD_RESET_PROTECTION = 0x0A
CMD_ENTER_PROGMODE_ISP = 0x10
CMD_LEAVE_PROGMODE_ISP = 0x11
CMD_CHIP_ERASE_ISP = 0x12
CMD_PROGRAM_FLASH_ISP = 0x13
CMD_READ_FLASH_ISP = 0x14
CMD_PROGRAM_EEPROM_ISP = 0x15
CMD_READ_EEPROM_ISP = 0x16
CMD_READ_SIGNATURE_ISP = 0x1B
CMD_SPI_MULTI = 0x1D

ST_OK = 0x00
ST_CMD_FAILED = 0xC0
ST_CMD_UNKNOWN = 0xC9


class Avrisp:
    def __init__(self, vid, pid, timeout_ms):
        dev = usb.core.find(idVendor=vid, idProduct=pid)
        if dev is None:
            raise RuntimeError("device %04x:%04x not found" % (vid, pid))
        self.dev = dev
        self.timeout = timeout_ms
        try:
            dev.set_configuration()
        except usb.core.USBError:
            pass
        cfg = dev.get_active_configuration()
        intf = cfg[(0, 0)]
        eps = list(intf)
        self.ep_out = next(
            e.bEndpointAddress for e in eps
            if usb.util.endpoint_direction(e.bEndpointAddress) ==
            usb.util.ENDPOINT_OUT)
        self.ep_in = next(
            e.bEndpointAddress for e in eps
            if usb.util.endpoint_direction(e.bEndpointAddress) ==
            usb.util.ENDPOINT_IN)
        # Drain anything left from a previous run.
        try:
            while True:
                self.dev.read(self.ep_in, PACKET, 20)
        except usb.core.USBError:
            pass

    def close(self):
        usb.util.dispose_resources(self.dev)

    def zlp(self):
        self.dev.write(self.ep_out, b"", self.timeout)

    def send_raw(self, data):
        self.dev.write(self.ep_out, bytes(data), self.timeout)

    def read_exact(self, count):
        out = bytearray()
        while len(out) < count:
            chunk = self.dev.read(self.ep_in, min(PACKET, count - len(out)),
                                  self.timeout)
            if chunk:
                out.extend(bytes(chunk))
        return bytes(out)

    def command(self, data, reply_len):
        self.send_raw(data)
        if len(data) % PACKET == 0:
            self.zlp()
        return self.read_exact(reply_len)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--vid", type=lambda x: int(x, 0), default=0x1209)
    parser.add_argument("--pid", type=lambda x: int(x, 0), default=0x0007)
    parser.add_argument("--timeout", type=int, default=2000,
                        help="USB transfer timeout in ms")
    args = parser.parse_args()

    try:
        dev = Avrisp(args.vid, args.pid, args.timeout)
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

    def status(name, reply, expect=ST_OK):
        ok = len(reply) >= 2 and reply[1] == expect
        check(name, ok, "reply=%s" % reply.hex(" "))
        return ok

    try:
        # --- V2 protocol basics -------------------------------------------
        r = dev.command([CMD_SIGN_ON], 13)
        check("sign_on", r == b"\x01\x00\x0aAVRISP_MK2", r.hex(" "))

        r = dev.command([CMD_SIGN_ON], 13)  # framing still in sync
        check("sign_on_again", r == b"\x01\x00\x0aAVRISP_MK2")

        for name, pid, expect in [
                ("param_build_low", 0x80, (4,)),
                ("param_build_high", 0x81, (5,)),
                ("param_hw", 0x90, (3,)),
                ("param_sw_major", 0x91, (1,)),
                ("param_sw_minor", 0x92, (2,)),
                ("param_reset_polarity", 0x9E, (1,)),
                ("param_sck", 0x98, (6,)),
                ("param_discharge", 0xA4, (7,)),
                ("param_vtarget", 0x94, (33, 50))]:
            r = dev.command([CMD_GET_PARAMETER, pid], 3)
            ok = (len(r) == 3 and r[0] == CMD_GET_PARAMETER and
                  r[1] == ST_OK and r[2] in expect)
            check(name, ok, "value=%d" % r[2] if len(r) == 3 else r.hex(" "))

        r = dev.command([CMD_SET_PARAMETER, 0x98, 3], 2)
        ok = len(r) == 2 and r[1] == ST_OK
        r2 = dev.command([CMD_GET_PARAMETER, 0x98], 3)
        check("set_get_sck", ok and len(r2) == 3 and r2[2] == 3,
              "sck=%d" % r2[2] if len(r2) == 3 else r2.hex(" "))
        dev.command([CMD_SET_PARAMETER, 0x98, 6], 2)

        status("set_readonly_param", dev.command([0x02, 0x94, 0x10], 2),
               ST_CMD_FAILED)
        status("get_unknown_param", dev.command([0x03, 0x7F], 2),
               ST_CMD_FAILED)
        r = dev.command([0x77], 2)
        check("unknown_command", r == b"\x77\xc9", r.hex(" "))

        r = dev.command([CMD_RESET_PROTECTION], 2)
        status("reset_protection", r)
        r = dev.command([CMD_LOAD_ADDRESS, 0, 0, 0, 0], 2)
        status("load_address", r)

        # --- ISP programming mode ----------------------------------------
        enter = [CMD_ENTER_PROGMODE_ISP, 10, 1, 2, 2, 0, 0x53, 3,
                 0xAC, 0x53, 0x00, 0x00]
        status("enter_progmode", dev.command(enter, 2))

        sig = []
        for idx in range(3):
            # Classic AVR READ SIGNATURE BYTE: 30 00 <addr> 00.
            r = dev.command([CMD_READ_SIGNATURE_ISP, 4,
                             0x30, 0x00, idx, 0x00], 4)
            ok = (len(r) == 4 and r[0] == CMD_READ_SIGNATURE_ISP and
                  r[1] == ST_OK and r[3] == ST_OK)
            sig.append(r[2] if ok else -1)
            check("read_signature_%d" % idx, ok,
                  "sig=%02x" % r[2] if len(r) >= 3 else r.hex(" "))
        check("signature_1e950f", sig == [0x1E, 0x95, 0x0F],
              " ".join("%02x" % b for b in sig))

        # Specialized single-byte reads: RetByte=4 selects the 4th SPI byte.
        for name, opcode, tx, expect in [
                ("read_fuse_low", 0x18, (0x50, 0x00, 0x00, 0x00), 0xFF),
                ("read_fuse_high", 0x18, (0x58, 0x08, 0x00, 0x00), 0xDA),
                ("read_fuse_ext", 0x18, (0x50, 0x08, 0x00, 0x00), 0xFD),
                ("read_lock", 0x1A, (0x58, 0x00, 0x00, 0x00), 0xFF),
                ("read_osccal", 0x1C, (0x38, 0x00, 0x00, 0x00), 0x80)]:
            r = dev.command([opcode, 4] + list(tx), 4)
            ok = (len(r) == 4 and r[0] == opcode and r[1] == ST_OK and
                  r[2] == expect and r[3] == ST_OK)
            check(name, ok, "value=%02x" % r[2] if len(r) >= 3 else r.hex(" "))

        r = dev.command([0x18, 5, 0x50, 0x00, 0x00, 0x00], 2)
        check("read_fuse_bad_retbyte", r == bytes([0x18, 0xCA]),
              r.hex(" "))

        img = bytes([0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88])
        status("load_addr_0", dev.command([CMD_LOAD_ADDRESS, 0, 0, 0, 0], 2))
        prog = bytes([CMD_PROGRAM_FLASH_ISP, 0x00, 0x08, 0x91, 5,
                      0x40, 0x4C, 0x20, 0x7F, 0x7F]) + img
        status("program_flash", dev.command(prog, 2))
        status("load_addr_0_b", dev.command([CMD_LOAD_ADDRESS, 0, 0, 0, 0], 2))
        r = dev.command([CMD_READ_FLASH_ISP, 0x00, 0x08, 0x20], 11)
        ok = (len(r) == 11 and r[0] == CMD_READ_FLASH_ISP and
              r[1] == ST_OK and r[2:10] == img and r[10] == ST_OK)
        check("read_flash", ok, r.hex(" "))

        # 256-byte flash read: 259-byte reply split into several IN packets.
        status("load_addr_0_c", dev.command([CMD_LOAD_ADDRESS, 0, 0, 0, 0], 2))
        r = dev.command([CMD_READ_FLASH_ISP, 0x01, 0x00, 0x20], 259)
        ok = (len(r) == 259 and r[0] == CMD_READ_FLASH_ISP and
              r[1] == ST_OK and r[2:10] == img and
              r[10:258] == b"\xff" * 248 and r[258] == ST_OK)
        check("read_flash_256", ok, "len=%d" % len(r))

        # 61-byte read gives exactly 64 bytes + a terminal ZLP.
        status("load_addr_0_d", dev.command([CMD_LOAD_ADDRESS, 0, 0, 0, 0], 2))
        r = dev.command([CMD_READ_FLASH_ISP, 0x00, 0x3D, 0x20], 64)
        ok = (len(r) == 64 and r[0] == CMD_READ_FLASH_ISP and
              r[1] == ST_OK and r[2:10] == img and
              r[63] == ST_OK and r[10:63] == b"\xff" * 53)
        check("read_flash_61_zlp", ok, "len=%d" % len(r))
        r = dev.command([CMD_SIGN_ON], 13)
        check("sign_on_after_zlp", r == b"\x01\x00\x0aAVRISP_MK2")

        # EEPROM programming / readback.
        eedata = bytes([0xA1, 0xB2, 0xC3])
        status("load_addr_0_e", dev.command([CMD_LOAD_ADDRESS, 0, 0, 0, 0], 2))
        eeprog = bytes([CMD_PROGRAM_EEPROM_ISP, 0x00, 0x03, 0x02, 3,
                        0xC0, 0x00, 0xA0, 0xFF, 0xFF]) + eedata
        status("program_eeprom", dev.command(eeprog, 2))
        status("load_addr_0_f", dev.command([CMD_LOAD_ADDRESS, 0, 0, 0, 0], 2))
        r = dev.command([CMD_READ_EEPROM_ISP, 0x00, 0x03, 0xA0], 6)
        ok = (len(r) == 6 and r[0] == CMD_READ_EEPROM_ISP and
              r[1] == ST_OK and r[2:5] == eedata and r[5] == ST_OK)
        check("read_eeprom", ok, r.hex(" "))

        # Arbitrary SPI exchange.
        r = dev.command([CMD_SPI_MULTI, 4, 1, 3,
                         0x30, 0x00, 0x00, 0x00], 4)
        ok = (len(r) == 4 and r[0] == CMD_SPI_MULTI and
              r[1] == ST_OK and r[2] == 0x1E and r[3] == ST_OK)
        check("spi_multi", ok, r.hex(" "))

        # Chip erase with ready/busy polling.
        erase = [CMD_CHIP_ERASE_ISP, 1, 1, 0xAC, 0x80, 0x00, 0x00]
        status("chip_erase", dev.command(erase, 2))
        status("load_addr_0_g", dev.command([CMD_LOAD_ADDRESS, 0, 0, 0, 0], 2))
        r = dev.command([CMD_READ_FLASH_ISP, 0x00, 0x08, 0x20], 11)
        ok = (len(r) == 11 and r[1] == ST_OK and
              r[2:10] == b"\xff" * 8 and r[10] == ST_OK)
        check("read_erased_flash", ok, r.hex(" "))

        # Full-size (64-byte) unknown command: reply only after a ZLP.
        full = bytes([0x77]) + b"\x00" * 63
        dev.send_raw(full)
        got_early = False
        try:
            dev.dev.read(dev.ep_in, PACKET, 150)
            got_early = True
        except usb.core.USBError:
            pass
        check("full_cmd_waits_for_zlp", not got_early)
        dev.zlp()
        r = dev.read_exact(2)
        check("full_cmd_reply_after_zlp", r == b"\x77\xc9", r.hex(" "))

        status("leave_progmode",
               dev.command([CMD_LEAVE_PROGMODE_ISP, 2, 3], 2))
        r = dev.command([CMD_SIGN_ON], 13)
        check("sign_on_final", r == b"\x01\x00\x0aAVRISP_MK2")
    except Exception as exc:  # noqa: BLE001 - smoke test reports any failure
        failures += 1
        print("FAIL exception: %s" % exc)
    finally:
        dev.close()

    if failures:
        print("%d failure(s)" % failures)
        return 1
    print("AVRISP TEST PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
