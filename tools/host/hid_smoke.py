#!/usr/bin/env python3
"""
nyausb HID hardware smoke test (Windows HID API through ctypes).

Talks to tests/hardware/esp32s3/hid (vendor-defined HID 1209:0004, 8-byte
unnumbered Input/Output/Feature reports) and checks:
  - HID collection opens and exposes 8-byte reports;
  - Feature report SET_REPORT (control) + GET_REPORT round-trip;
  - Output report on interrupt OUT is echoed back as an Input report on
    interrupt IN.

Usage:
  python tools/host/hid_smoke.py
  python tools/host/hid_smoke.py --vid 0x1209 --pid 0x0004
"""

import argparse
import ctypes
import sys
import time
from ctypes import wintypes

if sys.platform != "win32":
    print("This hardware smoke script uses the Windows HID API (hid.dll).",
          file=sys.stderr)
    raise SystemExit(2)

hid = ctypes.WinDLL("hid", use_last_error=True)
setupapi = ctypes.WinDLL("setupapi", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

GUID = type("GUID", (ctypes.Structure,), {
    "_fields_": [
        ("Data1", wintypes.DWORD),
        ("Data2", wintypes.WORD),
        ("Data3", wintypes.WORD),
        ("Data4", ctypes.c_ubyte * 8),
    ]
})

class SP_DEVICE_INTERFACE_DATA(ctypes.Structure):
    _fields_ = [
        ("cbSize", wintypes.DWORD),
        ("InterfaceClassGuid", GUID),
        ("Flags", wintypes.DWORD),
        ("Reserved", ctypes.c_void_p),
    ]

class SP_DEVICE_INTERFACE_DETAIL_DATA_W(ctypes.Structure):
    _fields_ = [
        ("cbSize", wintypes.DWORD),
        ("DevicePath", ctypes.c_wchar * 1),
    ]

class HIDD_ATTRIBUTES(ctypes.Structure):
    _fields_ = [
        ("Size", wintypes.ULONG),
        ("VendorID", wintypes.WORD),
        ("ProductID", wintypes.WORD),
        ("VersionNumber", wintypes.WORD),
    ]

class HIDP_CAPS(ctypes.Structure):
    _fields_ = [
        ("Usage", wintypes.USHORT),
        ("UsagePage", wintypes.USHORT),
        ("InputReportByteLength", wintypes.USHORT),
        ("OutputReportByteLength", wintypes.USHORT),
        ("FeatureReportByteLength", wintypes.USHORT),
        ("rest", ctypes.c_ubyte * 1024),
    ]

DIGCF_PRESENT = 0x02
DIGCF_DEVICEINTERFACE = 0x10
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
GENERIC_READ = 0x80000000
GENERIC_WRITE = 0x40000000
FILE_SHARE_READ = 0x01
FILE_SHARE_WRITE = 0x02
OPEN_EXISTING = 3
FILE_FLAG_OVERLAPPED = 0x40000000
HIDP_STATUS_SUCCESS = 0x00110000
WAIT_OBJECT_0 = 0
ERROR_IO_PENDING = 997

hid.HidD_GetHidGuid.argtypes = [ctypes.POINTER(GUID)]
hid.HidD_GetHidGuid.restype = None
hid.HidD_GetAttributes.argtypes = [wintypes.HANDLE,
                                  ctypes.POINTER(HIDD_ATTRIBUTES)]
hid.HidD_GetAttributes.restype = wintypes.BOOL
hid.HidD_GetPreparsedData.argtypes = [wintypes.HANDLE,
                                     ctypes.POINTER(ctypes.c_void_p)]
hid.HidD_GetPreparsedData.restype = wintypes.BOOL
hid.HidD_FreePreparsedData.argtypes = [ctypes.c_void_p]
hid.HidD_FreePreparsedData.restype = wintypes.BOOL
hid.HidP_GetCaps.argtypes = [ctypes.c_void_p, ctypes.POINTER(HIDP_CAPS)]
hid.HidP_GetCaps.restype = ctypes.c_long
hid.HidD_SetFeature.argtypes = [wintypes.HANDLE, ctypes.c_void_p,
                                wintypes.ULONG]
hid.HidD_SetFeature.restype = wintypes.BOOL
hid.HidD_GetFeature.argtypes = [wintypes.HANDLE, ctypes.c_void_p,
                                wintypes.ULONG]
hid.HidD_GetFeature.restype = wintypes.BOOL

setupapi.SetupDiGetClassDevsW.argtypes = [ctypes.POINTER(GUID), wintypes.LPCWSTR,
                                         wintypes.HWND, wintypes.DWORD]
setupapi.SetupDiGetClassDevsW.restype = wintypes.HANDLE
setupapi.SetupDiEnumDeviceInterfaces.argtypes = [
    wintypes.HANDLE, ctypes.c_void_p, ctypes.POINTER(GUID),
    wintypes.DWORD, ctypes.POINTER(SP_DEVICE_INTERFACE_DATA)]
setupapi.SetupDiEnumDeviceInterfaces.restype = wintypes.BOOL
setupapi.SetupDiGetDeviceInterfaceDetailW.argtypes = [
    wintypes.HANDLE, ctypes.POINTER(SP_DEVICE_INTERFACE_DATA),
    ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD),
    ctypes.c_void_p]
setupapi.SetupDiGetDeviceInterfaceDetailW.restype = wintypes.BOOL
setupapi.SetupDiDestroyDeviceInfoList.argtypes = [wintypes.HANDLE]
setupapi.SetupDiDestroyDeviceInfoList.restype = wintypes.BOOL

kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD,
                                 wintypes.DWORD, ctypes.c_void_p,
                                 wintypes.DWORD, wintypes.DWORD,
                                 wintypes.HANDLE]
kernel32.CreateFileW.restype = wintypes.HANDLE
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.CloseHandle.restype = wintypes.BOOL
kernel32.CreateEventW.argtypes = [ctypes.c_void_p, wintypes.BOOL,
                                  wintypes.BOOL, wintypes.LPCWSTR]
kernel32.CreateEventW.restype = wintypes.HANDLE
kernel32.ResetEvent.argtypes = [wintypes.HANDLE]
kernel32.ResetEvent.restype = wintypes.BOOL
kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
kernel32.WaitForSingleObject.restype = wintypes.DWORD
kernel32.GetOverlappedResult.argtypes = [wintypes.HANDLE,
                                         ctypes.c_void_p,
                                         ctypes.POINTER(wintypes.DWORD),
                                         wintypes.BOOL]
kernel32.GetOverlappedResult.restype = wintypes.BOOL
kernel32.CancelIo.argtypes = [wintypes.HANDLE]
kernel32.CancelIo.restype = wintypes.BOOL
kernel32.ReadFile.argtypes = [wintypes.HANDLE, ctypes.c_void_p,
                              wintypes.DWORD, ctypes.POINTER(wintypes.DWORD),
                              ctypes.c_void_p]
kernel32.ReadFile.restype = wintypes.BOOL
kernel32.WriteFile.argtypes = [wintypes.HANDLE, ctypes.c_void_p,
                               wintypes.DWORD, ctypes.POINTER(wintypes.DWORD),
                               ctypes.c_void_p]
kernel32.WriteFile.restype = wintypes.BOOL


class OVERLAPPED(ctypes.Structure):
    _fields_ = [
        ("Internal", ctypes.c_void_p),
        ("InternalHigh", ctypes.c_void_p),
        ("Offset", wintypes.DWORD),
        ("OffsetHigh", wintypes.DWORD),
        ("hEvent", wintypes.HANDLE),
    ]


def win_error(prefix):
    err = ctypes.get_last_error()
    return "%s failed (WinError %d)" % (prefix, err)


def enumerate_hid_paths():
    guid = GUID()
    hid.HidD_GetHidGuid(ctypes.byref(guid))
    devs = setupapi.SetupDiGetClassDevsW(
        ctypes.byref(guid), None, None, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE)
    if devs == INVALID_HANDLE_VALUE:
        raise OSError(win_error("SetupDiGetClassDevs"))
    paths = []
    try:
        index = 0
        while True:
            iface = SP_DEVICE_INTERFACE_DATA()
            iface.cbSize = ctypes.sizeof(iface)
            ok = setupapi.SetupDiEnumDeviceInterfaces(
                devs, None, ctypes.byref(guid), index, ctypes.byref(iface))
            if not ok:
                break
            index += 1
            buf = ctypes.create_string_buffer(2048)
            detail = ctypes.cast(buf, ctypes.POINTER(
                SP_DEVICE_INTERFACE_DETAIL_DATA_W))
            detail.contents.cbSize = ctypes.sizeof(
                SP_DEVICE_INTERFACE_DETAIL_DATA_W)
            required = wintypes.DWORD(0)
            ok = setupapi.SetupDiGetDeviceInterfaceDetailW(
                devs, ctypes.byref(iface), buf, len(buf),
                ctypes.byref(required), None)
            if not ok:
                continue
            path = ctypes.wstring_at(ctypes.addressof(buf) + 4)
            paths.append(path)
    finally:
        setupapi.SetupDiDestroyDeviceInfoList(devs)
    return paths


class HidDevice:
    def __init__(self, handle):
        self.handle = handle
        self.in_len = 0
        self.out_len = 0
        self.feature_len = 0
        self.has_report_id = False
        self.overlapped = OVERLAPPED()
        self.overlapped.hEvent = kernel32.CreateEventW(None, True, False, None)

    @classmethod
    def open(cls, vid, pid):
        for path in enumerate_hid_paths():
            handle = kernel32.CreateFileW(
                path, GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE, None, OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED, None)
            if handle == INVALID_HANDLE_VALUE:
                continue
            attrib = HIDD_ATTRIBUTES()
            attrib.Size = ctypes.sizeof(attrib)
            if not hid.HidD_GetAttributes(handle, ctypes.byref(attrib)):
                kernel32.CloseHandle(handle)
                continue
            if attrib.VendorID != vid or attrib.ProductID != pid:
                kernel32.CloseHandle(handle)
                continue
            dev = cls(handle)
            if not dev._query_caps():
                dev.close()
                continue
            return dev
        return None

    def _query_caps(self):
        pp = ctypes.c_void_p()
        if not hid.HidD_GetPreparsedData(self.handle, ctypes.byref(pp)):
            return False
        try:
            caps = HIDP_CAPS()
            rc = hid.HidP_GetCaps(pp, ctypes.byref(caps))
            if rc != HIDP_STATUS_SUCCESS:
                return False
            self.in_len = caps.InputReportByteLength
            self.out_len = caps.OutputReportByteLength
            self.feature_len = caps.FeatureReportByteLength
        finally:
            hid.HidD_FreePreparsedData(pp)
        # The descriptor uses no Report IDs, but the Windows HID API adds a
        # leading report-ID byte (0) in front of each report buffer.
        self.has_report_id = self.in_len >= 9 and self.out_len >= 9 and \
            self.feature_len >= 9
        return True

    def close(self):
        if self.handle not in (None, INVALID_HANDLE_VALUE):
            kernel32.CloseHandle(self.handle)
            self.handle = None
        if self.overlapped.hEvent:
            kernel32.CloseHandle(self.overlapped.hEvent)
            self.overlapped.hEvent = None

    def _api_buf(self, payload, length):
        data = bytes(payload)
        if not self.has_report_id:
            return data, len(data)
        buf = b"\x00" + data
        if len(buf) < length:
            buf += b"\x00" * (length - len(buf))
        return buf, length

    def _payload(self, buf, length, payload_len):
        raw = bytes(buf[:length])
        if self.has_report_id and raw and raw[0] == 0:
            raw = raw[1:]
        return raw[:payload_len]

    def set_feature(self, payload):
        buf, length = self._api_buf(payload, self.feature_len)
        cbuf = ctypes.create_string_buffer(buf, len(buf))
        ok = hid.HidD_SetFeature(self.handle, cbuf, length)
        if not ok:
            raise OSError(win_error("HidD_SetFeature"))

    def get_feature(self, payload_len):
        buf = ctypes.create_string_buffer(self.feature_len)
        ok = hid.HidD_GetFeature(self.handle, buf, self.feature_len)
        if not ok:
            raise OSError(win_error("HidD_GetFeature"))
        return self._payload(buf.raw, self.feature_len, payload_len)

    def _overlapped_io(self, fn, buf, length, timeout_ms):
        ov = ctypes.byref(self.overlapped)
        kernel32.ResetEvent(self.overlapped.hEvent)
        done = wintypes.DWORD(0)
        ok = fn(self.handle, buf, length, ctypes.byref(done), ov)
        if not ok:
            err = ctypes.get_last_error()
            if err != ERROR_IO_PENDING:
                raise OSError(win_error("HID overlapped I/O"))
        wait = kernel32.WaitForSingleObject(self.overlapped.hEvent, timeout_ms)
        if wait != WAIT_OBJECT_0:
            kernel32.CancelIo(self.handle)
            raise TimeoutError("HID I/O timeout")
        if not kernel32.GetOverlappedResult(self.handle, ov,
                                           ctypes.byref(done), False):
            raise OSError(win_error("GetOverlappedResult"))
        return done.value

    def write_output(self, payload):
        buf, length = self._api_buf(payload, self.out_len)
        cbuf = ctypes.create_string_buffer(buf, len(buf))
        return self._overlapped_io(kernel32.WriteFile, cbuf, length, 1000)

    def read_input(self, payload_len, timeout_ms=1500):
        cbuf = ctypes.create_string_buffer(self.in_len)
        n = self._overlapped_io(kernel32.ReadFile, cbuf, self.in_len,
                                timeout_ms)
        return self._payload(cbuf.raw, n, payload_len)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vid", type=lambda x: int(x, 0), default=0x1209)
    parser.add_argument("--pid", type=lambda x: int(x, 0), default=0x0004)
    args = parser.parse_args()

    failures = 0
    dev = HidDevice.open(args.vid, args.pid)
    if dev is None:
        print("HID device %04x:%04x not found" % (args.vid, args.pid),
              file=sys.stderr)
        return 2
    try:
        print("PASS hid_open %04x:%04x (in=%d out=%d feature=%d%s)" % (
            args.vid, args.pid, dev.in_len, dev.out_len, dev.feature_len,
            ", report-id byte" if dev.has_report_id else ""))

        feature = bytes((0x21 + i) & 0xFF for i in range(8))
        try:
            dev.set_feature(feature)
            got = dev.get_feature(8)
            ok = got == feature
            print("%s feature_report_set_get" % ("PASS" if ok else "FAIL"))
            if not ok:
                print("  expected %s, got %s" % (feature.hex(), got.hex()))
                failures += 1
        except Exception as exc:
            print("FAIL feature_report_set_get: %s" % exc)
            failures += 1

        for offset in (0x30, 0x80):
            payload = bytes((offset + i) & 0xFF for i in range(8))
            try:
                time.sleep(0.02)
                dev.write_output(payload)
                got = dev.read_input(8, 1500)
                ok = got == payload
                print("%s output_to_input_echo_%02x" % (
                    "PASS" if ok else "FAIL", offset))
                if not ok:
                    print("  expected %s, got %s" % (payload.hex(), got.hex()))
                    failures += 1
            except Exception as exc:
                print("FAIL output_to_input_echo_%02x: %s" % (offset, exc))
                failures += 1
    finally:
        dev.close()

    print("\n%d failure(s)" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
