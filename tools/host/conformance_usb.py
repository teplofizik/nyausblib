#!/usr/bin/env python3
"""
nyausb hardware backend conformance host script.

Drives firmware built with nyausb::conformance_device over a real USB host
using pyusb (libusb). Performs the same protocol checks as the C host test
(tests/host/test_conformance.c) where they are observable through a real OS:

  - vendor PING and GET_INFO;
  - SET_PAYLOAD / GET_PAYLOAD (4, 200, 256 bytes, multi-packet control);
  - READ_PATTERN (ZLP, short packets, multi-packet control IN);
  - STALL and REJECT_DATA;
  - bulk loopback echo;
  - backpressure (9 x 64-byte OUT packets, then NAK/timeout) and drain;
  - periodic interrupt IN notifications driven by SOF;
  - SET_FEATURE/CLEAR_FEATURE(ENDPOINT_HALT) for bulk OUT and bulk IN.

Not covered here (covered by the C host test because pyusb cannot express
these at the high-level control transfer API):
  - short control OUT data stages with wLength > len(data);
  - zero-length control OUT data stage;
  - reset/re-enumeration in the middle of a transfer.
Also, an extra ZLP after a 64-byte bulk packet is transparent to this script:
reads use read_exact(), which skips zero-length completions.

Usage:
  python conformance_usb.py --vid 0x1209 --pid 0x0002
  python conformance_usb.py --vid 0x1209 --pid 0x0002 --timeout 1000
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


REQ_PING = 0x01
REQ_SET_PAYLOAD = 0x02
REQ_GET_PAYLOAD = 0x03
REQ_STALL = 0x04
REQ_READ_PATTERN = 0x06
REQ_SET_MODE = 0x07
REQ_GET_INFO = 0x08
REQ_REJECT_DATA = 0x09

MODE_DISCARD_RX = 0x0001
MODE_PERIODIC_INT = 0x0002

RT_VENDOR_IF_IN = 0xC1
RT_VENDOR_IF_OUT = 0x41
RT_STD_EP_OUT = 0x02
RT_STD_EP_IN = 0x82

SIGNATURE = b"NYAUSB-CONF-0001"


def pattern_bytes(n):
    return bytes(((i * 13 + 0x5A) & 0xFF) for i in range(n))


class ConformanceDevice:
    def __init__(self, vid, pid, timeout_ms):
        self.timeout = timeout_ms
        self.dev = usb.core.find(idVendor=vid, idProduct=pid)
        if self.dev is None:
            raise RuntimeError(
                "device %04x:%04x not found" % (vid, pid)
            )
        self.iface = None
        self.ep_out = None
        self.ep_in = None
        self.ep_int = None
        self._select_interface()
        self._claim()

    def _select_interface(self):
        try:
            cfg = self.dev.get_active_configuration()
        except usb.core.USBError:
            self.dev.set_configuration(1)
            cfg = self.dev.get_active_configuration()
        for intf in cfg:
            if (intf.bInterfaceClass != 0xFF or
                    intf.bInterfaceSubClass != 0 or
                    intf.bInterfaceProtocol != 0):
                continue
            bulk_out = bulk_in = int_in = None
            for ep in intf:
                etype = ep.bmAttributes & 0x03
                is_in = (ep.bEndpointAddress & 0x80) != 0
                if etype == 2 and not is_in:
                    bulk_out = ep.bEndpointAddress
                elif etype == 2 and is_in:
                    bulk_in = ep.bEndpointAddress
                elif etype == 3 and is_in:
                    int_in = ep.bEndpointAddress
            if bulk_out and bulk_in and int_in:
                self.iface = intf.bInterfaceNumber
                self.ep_out = bulk_out
                self.ep_in = bulk_in
                self.ep_int = int_in
                return
        raise RuntimeError(
            "conformance vendor interface with bulk OUT/IN and interrupt IN "
            "not found"
        )

    def _claim(self):
        try:
            if self.dev.is_kernel_driver_active(self.iface):
                self.dev.detach_kernel_driver(self.iface)
        except (NotImplementedError, usb.core.USBError):
            pass
        usb.util.claim_interface(self.dev, self.iface)

    def release(self):
        try:
            usb.util.release_interface(self.dev, self.iface)
        except usb.core.USBError:
            pass

    def ctrl_in(self, req, value=0, length=0):
        return bytes(self.dev.ctrl_transfer(
            RT_VENDOR_IF_IN, req, value, self.iface, length,
            timeout=self.timeout))

    def ctrl_out(self, req, value=0, data=b""):
        return self.dev.ctrl_transfer(
            RT_VENDOR_IF_OUT, req, value, self.iface, data,
            timeout=self.timeout)

    def get_info(self):
        data = self.ctrl_in(REQ_GET_INFO, length=16)
        if len(data) != 16:
            raise AssertionError("GET_INFO returned %d bytes" % len(data))
        return {
            "version": data[0],
            "mode": data[2] | (data[3] << 8),
            "ctrl_len": data[4] | (data[5] << 8),
            "rx_count": data[6] | (data[7] << 8),
            "ctrl_accept": (data[8] | (data[9] << 8) |
                            (data[10] << 16) | (data[11] << 24)),
            "out_count": (data[12] | (data[13] << 8) |
                          (data[14] << 16) | (data[15] << 24)),
        }

    def read_exact(self, ep, size, allow_empty=True):
        """Read exactly size bytes, skipping zero-length completions."""
        out = bytearray()
        deadline = time.monotonic() + (self.timeout / 1000.0) * 4 + 0.5
        while len(out) < size:
            remaining = size - len(out)
            try:
                chunk = self.dev.read(ep, min(remaining, 64),
                                      timeout=self.timeout)
            except usb.core.USBTimeoutError as exc:
                raise AssertionError(
                    "timeout waiting for %d bytes (got %d)" %
                    (size, len(out))) from exc
            chunk = bytes(chunk)
            if not chunk:
                if not allow_empty:
                    raise AssertionError("unexpected zero-length packet")
                if time.monotonic() > deadline:
                    raise AssertionError(
                        "no progress while reading %d bytes" % size)
                time.sleep(0.001)
                continue
            out.extend(chunk)
        return bytes(out)

    def consume_zlp(self, timeout_ms=500):
        """Consume the trailing zero-length packet of a 64-byte echo."""
        try:
            zlp = bytes(self.dev.read(self.ep_in, 64, timeout=timeout_ms))
        except usb.core.USBTimeoutError as exc:
            raise AssertionError("expected trailing ZLP, got timeout") from exc
        if len(zlp) != 0:
            raise AssertionError(
                "expected trailing ZLP, got %d data bytes" % len(zlp))

    def expect_error(self, func, what):
        try:
            func()
        except usb.core.USBError:
            return
        raise AssertionError("%s: expected USB error (STALL/timeout)" % what)


def run_cases(dev, skip_sof=False):
    results = []

    def case(name, func):
        try:
            func()
        except Exception as exc:  # noqa: BLE001 - report every case
            results.append((name, False, str(exc)))
            print("FAIL %s: %s" % (name, exc))
        else:
            results.append((name, True, ""))
            print("PASS %s" % name)

    def case_ping():
        data = dev.ctrl_in(REQ_PING, length=16)
        assert data == SIGNATURE, "unexpected signature %r" % (data,)
        info = dev.get_info()
        assert info["version"] == 1, "version %d" % info["version"]
        assert info["mode"] == 0, "initial mode %d" % info["mode"]

    def case_payload():
        payload4 = bytes([1, 2, 3, 4])
        assert dev.ctrl_out(REQ_SET_PAYLOAD, data=payload4) == 4
        assert dev.ctrl_in(REQ_GET_PAYLOAD, length=32) == payload4

        payload200 = bytes((i * 11 + 1) & 0xFF for i in range(200))
        assert dev.ctrl_out(REQ_SET_PAYLOAD, data=payload200) == 200
        got = dev.ctrl_in(REQ_GET_PAYLOAD, length=255)
        assert got == payload200, "200-byte payload mismatch"
        info = dev.get_info()
        assert info["ctrl_len"] == 200, info["ctrl_len"]

        payload256 = bytes((i * 7 + 3) & 0xFF for i in range(256))
        assert dev.ctrl_out(REQ_SET_PAYLOAD, data=payload256) == 256
        got = dev.ctrl_in(REQ_GET_PAYLOAD, length=300)
        assert got == payload256, "256-byte payload mismatch"
        info = dev.get_info()
        assert info["ctrl_len"] == 256, info["ctrl_len"]

        dev.expect_error(
            lambda: dev.ctrl_out(REQ_REJECT_DATA, data=bytes(10)),
            "REJECT_DATA")
        assert dev.ctrl_in(REQ_GET_PAYLOAD, length=256) == payload256
        dev.expect_error(
            lambda: dev.ctrl_in(REQ_STALL, length=8), "STALL request")

    def case_pattern():
        cases = [
            (64, 255, 64),
            (64, 64, 64),
            (64, 65, 64),
            (63, 255, 63),
            (128, 200, 128),
            (300, 300, 300),
            (0, 10, 0),
            (200, 100, 100),
            (256, 256, 256),
            (130, 255, 130),
        ]
        for n, wlen, expected_len in cases:
            got = dev.ctrl_in(REQ_READ_PATTERN, value=n, length=wlen)
            want = pattern_bytes(n)[:expected_len]
            assert got == want, "pattern N=%d wLength=%d: got %d bytes" % (
                n, wlen, len(got))

    def case_loopback():
        data = bytes((i * 5 + 7) & 0xFF for i in range(64))
        # Basic 10-byte echo.
        assert dev.dev.write(dev.ep_out, data[:10],
                             timeout=dev.timeout) == 10
        got = dev.read_exact(dev.ep_in, 10)
        assert got == data[:10], "10-byte echo mismatch"
        # 64-byte echo ends with a trailing ZLP (consumed explicitly so the
        # next case starts with an idle IN endpoint).
        assert dev.dev.write(dev.ep_out, data,
                             timeout=dev.timeout) == 64
        got = dev.read_exact(dev.ep_in, 64)
        assert got == data, "64-byte echo mismatch"
        dev.consume_zlp()

    def case_backpressure():
        bulk = bytes((i * 7 + 0x21) & 0xFF for i in range(9 * 64))
        info0 = dev.get_info()
        for k in range(9):
            written = dev.dev.write(dev.ep_out, bulk[k * 64:(k + 1) * 64],
                                    timeout=dev.timeout)
            assert written == 64, "OUT packet %d wrote %d" % (k, written)
        info1 = dev.get_info()
        assert info1["rx_count"] == 512, "ring %d != 512" % info1["rx_count"]
        assert info1["out_count"] == info0["out_count"] + 9, "out_count"
        # 10th packet must be NAKed (bulk write times out).
        dev.expect_error(
            lambda: dev.dev.write(dev.ep_out, bulk[:64],
                                  timeout=dev.timeout),
            "10th bulk OUT")
        time.sleep(0.02)
        # Drain all 576 bytes. The last 64-byte chunk carries a trailing ZLP.
        got = dev.read_exact(dev.ep_in, 9 * 64)
        assert got == bulk, "backpressure echo mismatch"
        dev.consume_zlp()
        info2 = dev.get_info()
        assert info2["rx_count"] == 0, "ring not drained: %d" % info2["rx_count"]
        time.sleep(0.05)
        # OUT works again after draining.
        assert dev.dev.write(dev.ep_out, bulk[:16],
                             timeout=dev.timeout) == 16
        assert dev.read_exact(dev.ep_in, 16) == bulk[:16]

    def case_mode():
        # DISCARD_RX: data is accepted but not echoed.
        dev.ctrl_out(REQ_SET_MODE, value=MODE_DISCARD_RX)
        payload = bytes(range(20))
        assert dev.dev.write(dev.ep_out, payload,
                             timeout=dev.timeout) == 20
        info = dev.get_info()
        assert info["mode"] == MODE_DISCARD_RX, info["mode"]
        assert info["rx_count"] == 0, info["rx_count"]
        try:
            got = bytes(dev.dev.read(dev.ep_in, 20, timeout=150))
            assert got == b"", "unexpected echo in DISCARD_RX: %r" % (got,)
        except usb.core.USBTimeoutError:
            pass
        dev.ctrl_out(REQ_SET_MODE, value=0)
        # Echo works again.
        assert dev.dev.write(dev.ep_out, payload,
                             timeout=dev.timeout) == 20
        assert dev.read_exact(dev.ep_in, 20) == payload

    def case_periodic_int():
        dev.ctrl_out(REQ_SET_MODE, value=MODE_PERIODIC_INT)
        first = dev.read_exact(dev.ep_int, 8)
        assert first[0] == 0xC0 and first[3] == 0x0F, "int header %r" % first
        c0 = first[1] | (first[2] << 8)
        second = dev.read_exact(dev.ep_int, 8)
        c1 = second[1] | (second[2] << 8)
        assert second[0] == 0xC0, "int header2 %r" % second
        assert c1 == ((c0 + 1) & 0xFFFF), "int counter %d -> %d" % (c0, c1)
        dev.ctrl_out(REQ_SET_MODE, value=0)

    def ctrl_ep_no_data(bm, req, addr):
        dev.dev.ctrl_transfer(bm, req, 0, addr, 0, timeout=dev.timeout)

    def ep_status(addr):
        return dev.dev.ctrl_transfer(
            RT_STD_EP_IN, 0x00, 0, addr, 2, timeout=dev.timeout)

    def case_halt_out():
        ctrl_ep_no_data(RT_STD_EP_OUT, 0x03, dev.ep_out)
        assert ep_status(dev.ep_out)[0] & 1, "OUT halt status not set"
        dev.expect_error(
            lambda: dev.dev.write(dev.ep_out, b"\x01\x02\x03",
                                  timeout=dev.timeout),
            "bulk OUT while halted")
        # libusb clear_halt both sends CLEAR_FEATURE(ENDPOINT_HALT) and resets
        # the host-side pipe; a raw control transfer is not enough after a
        # STALL on Windows.
        dev.dev.clear_halt(dev.ep_out)
        assert (ep_status(dev.ep_out)[0] & 1) == 0, "OUT halt not cleared"
        time.sleep(0.02)
        payload = b"HALT-OUT-RECOVER"
        assert dev.dev.write(dev.ep_out, payload,
                             timeout=dev.timeout) == len(payload)
        assert dev.read_exact(dev.ep_in, len(payload)) == payload

    def case_halt_in():
        # Halt IN, queue echo data, clear halt: queued data is sent.
        ctrl_ep_no_data(RT_STD_EP_OUT, 0x03, dev.ep_in)
        assert ep_status(dev.ep_in)[0] & 1, "IN halt status not set"
        payload = b"1234567"
        assert dev.dev.write(dev.ep_out, payload,
                             timeout=dev.timeout) == len(payload)
        time.sleep(0.02)
        dev.dev.clear_halt(dev.ep_in)
        assert (ep_status(dev.ep_in)[0] & 1) == 0, "IN halt not cleared"
        assert dev.read_exact(dev.ep_in, len(payload)) == payload

    case("ping_and_info", case_ping)
    case("control_payload", case_payload)
    case("read_pattern", case_pattern)
    case("loopback", case_loopback)
    case("backpressure", case_backpressure)
    case("mode_discard_rx", case_mode)
    case("halt_clear_out", case_halt_out)
    case("halt_clear_in", case_halt_in)
    if not skip_sof:
        case("periodic_interrupt", case_periodic_int)

    failed = [name for name, ok, _ in results if not ok]
    print("\n%d case(s), %d failure(s)" % (len(results), len(failed)))
    return len(failed) == 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vid", type=lambda s: int(s, 0), required=True,
                        help="USB vendor ID (e.g. 0x1209)")
    parser.add_argument("--pid", type=lambda s: int(s, 0), required=True,
                        help="USB product ID (e.g. 0x0002)")
    parser.add_argument("--timeout", type=int, default=500,
                        help="USB transfer timeout in ms (default 500)")
    parser.add_argument("--skip-sof", action="store_true",
                        help="skip the SOF-driven interrupt test")
    args = parser.parse_args(argv)

    dev = ConformanceDevice(args.vid, args.pid, args.timeout)
    try:
        ok = run_cases(dev, skip_sof=args.skip_sof)
    finally:
        dev.release()
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
