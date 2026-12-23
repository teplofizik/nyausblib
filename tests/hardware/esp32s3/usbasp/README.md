# ESP32-S3 USBasp + TPI programmer

Firmware for the `nyausb::usbasp` function (vendor control requests on EP0,
no non-control endpoints) with real ISP and TPI pins.

- Native VID:PID `16C0:05DC`, manufacturer `www.fischl.de`, product `USBasp`,
  serial `ESP32S3-USBASP`
- WCID (MS OS 1.0) descriptors request WinUSB automatically on Windows
- `USBASP_CAP_TPI` capability bit is reported (`GETCAPABILITIES` -> `01 00 00 00`)

## Pins (ESP32-S3 DevKitC-1)

| ESP32-S3 | AVR ISP | TPI | Arduino Nano |
|---|---|---|---|
| GPIO4 | SCK | TPICLK | D13 |
| GPIO5 | MOSI | TPIDATA (open-drain + pull-up) | D11 |
| GPIO6 | MISO | - | D12 (1k/2k divider for 5 V targets) |
| GPIO7 | RESET | RESET | RESET |
| GND | GND | GND | GND |

ESP32-S3 GPIO are 3.3 V only. A 5 V target must not drive MISO directly:
use a divider on D12 -> GPIO6 (1 kOhm top, 2 kOhm to GND -> 3.33 V). SCK/MOSI/
RESET at 3.3 V work with 5 V AVR inputs; a 3.3 V target can be connected
directly.

The ISP bit-bang SPI clock is derived from the USBasp SCK option table, with
half-period clamped to >= 2 us (~200 kHz max). `ENABLEPROG` automatically
lowers the SCK option (from 1.5 MHz for AUTO down to 500 Hz) until the target
returns the `0x53` acknowledge.

## Build / flash

```sh
pio run -d tests/hardware/esp32s3/usbasp -e esp32s3
pio run -d tests/hardware/esp32s3/usbasp -e esp32s3 -t upload
```

`platformio.ini` uses `upload_port = COM45` (CH343 UART); change it or pass
`--upload-port COMxx` if the board has a different port. Use the native USB
port for the USBasp device itself.

## Verify

Without a target (Windows: x64 `libusb-1.0.dll` in PATH; WinUSB is installed
automatically via WCID):

```sh
python tools/host/usbasp_smoke.py --vid 0x16C0 --pid 0x05DC
```

Expected: `USBASP TEST PASS`. Without a target `TRANSMIT`/reads return `FF`
(MISO pull-up), `ENABLEPROG` returns `1` after trying all SCK options, TPI raw
reads return `00`.

With an AVR ISP target (Arduino Nano / ATmega328P): `avrdude -c usbasp -p m328p`
(newer avrdude built with libusb-1.0) or the same control requests through
pyusb; `ENABLEPROG` should return `0`, signature `1E 95 0F`, fuses `FF DA FD`.

With a TPI target (ATtiny4/5/9/10/20/40): `avrdude -c usbasp -p t10` (or
t20/t40) — TPI framing is generated in `src/main.c` (start, 8 bits LSB first,
even parity, 2 stop bits; 32 clocks at connect). XMEGA (PDI) is **not**
supported by USBasp/TPI; it needs a PDI/XPROG implementation.

## Status

- Built with PlatformIO/ESP-IDF (`RAM 15600 B`, `flash 234265 B`), flashed on
  ESP32-S3 DevKitC-1 (COM45).
- Windows enumerates `USB\VID_16C0&PID_05DC\ESP32S3-USBASP` with service WinUSB
  (WCID), manufacturer/product/serial strings as above; interface class `0xFF`,
  `bNumEndpoints = 0`.
- `python tools/host/usbasp_smoke.py --vid 0x16C0 --pid 0x05DC`:
  `USBASP TEST PASS` (all 21 checks) with no AVR target connected.
- Real AVR/TPI target verification pending.
