# ESP32-S3 AVRISP mkII GPIO programmer (real ISP pins)

Firmware for the nyausb AVRISP mkII function (`nyausb::avrisp`) that talks to
a real AVR target over bit-banged SPI mode 0 + RESET, instead of the built-in
`isp_sim_t` emulator used by `tests/hardware/esp32s3/avrisp`.

- `1209:0007`, product `nyausb AVRISP`, serial `ESP32S3-AVRISP`
- bulk OUT `0x01` / bulk IN `0x81`, vendor-specific interface `0xFF`
- `src/main.c`: GPIO bit-bang SPI, RESET control, SCK table (`SCK_DURATION`
  index -> Atmel frequency table, bit-bang capped at ~200 kHz)

## Pins (ESP32-S3 DevKitC-1)

| ESP32-S3 | AVR ISP | Arduino Nano pin |
|---|---|---|
| GPIO4 | SCK | D13 |
| GPIO5 | MOSI | D11 |
| GPIO6 | MISO | D12 |
| GPIO7 | RESET | RESET |
| GND | GND | GND |
| 5V / 3V3 | VCC (target power) | 5V (or 3V3) |

ESP32-S3 GPIO are **3.3 V only**. A 5 V Arduino Nano must not drive MISO
(GPIO6) directly: put a divider on D12 -> GPIO6, e.g. 1 kOhm from D12 to GPIO6
and 2 kOhm from GPIO6 to GND (1 kOhm + two 1 kOhm in series also works:
5 V * 2/3 = 3.33 V). SCK/MOSI/RESET driven at 3.3 V into a 5 V AVR are above
VIH (0.6 * VCC = 3.0 V) and normally work with short wires. Alternatively
power the target from 3.3 V (then direct connection is safe; run the AVR at
8 MHz or below). Grounds must be common.

## XMEGA PDI (XPROG)

The same firmware also speaks AVRISP mkII XPROG for XMEGA PDI:

- `PDI_CLK = GPIO6` (MISO line), `PDI_DATA = GPIO4` (bidirectional SCK
  line). GPIO5/GPIO7 are unused in PDI mode.
- Atmel-ICE reference values for the ATxmega128A4U target:
  signature `1E 97 46` at `0x01000090`, fuses `FF 00 FF FF FE F7` at
  `0x008F0020`, lock `FF` at `0x008F0027`, flash start `0c 94 20 01 ...`
  at `0x00800000`.
- PDI clock is bit-banged at ~100 kHz. The XMEGA disables PDI after
  ~100 us without clocks, so `usb_task` emits idle clocks (`DATA=1`)
  between USB events and in the idle loop. Idle task CPU0 is removed
  from the ESP-IDF Task WDT because the tight PDI loop runs on CPU0 and
  a 5 s WDT warning over UART would otherwise pause PDI.
- XPROG protocol implementation (`src/functions/avrisp/avrisp.c`) uses
  the Atmel-ICE sequence: `CTRL=0xC6`, `STATUS=0xFD`, `KEY`;
  `NVM.CMD=0`, `NVM.DATA0=0xFF` + readback; `READ_FUSES=0x07` for
  fuses/lock, `READ_NVM=0x43` for flash/EEPROM; `REPEAT` as `0xA1 lo hi`.
- Verified on hardware: full 128 KiB flash backup (`0x00800000`,
  `0x20000`) with SHA-256
  `b971bbc3701677b3b0d88dcca0376daf2a3e9d72691b3701f38e733ee8211cf8`,
  page write/readback and page erase on `0x00810000` (restored to `FF`).

## Build / flash

```sh
pio run -d tests/hardware/esp32s3/avrisp_hw -e esp32s3
pio run -d tests/hardware/esp32s3/avrisp_hw -e esp32s3 -t upload
```

`platformio.ini` uses `upload_port = COM45` (CH343 UART of the ESP32-S3
DevKitC-1); change it or pass `--upload-port` if needed. The native USB port
must be connected to the host for the USB device; the firmware uses the same
VID/PID/serial as `avrisp`, so an already installed WinUSB driver keeps
working.

## Verify on a real AVR target

Non-destructive probe (SIGN_ON, ENTER_PROGMODE_ISP, signature, fuses, first
32 flash bytes, LEAVE_PROGMODE_ISP):

```sh
python tools/host/avrisp_probe.py --vid 0x1209 --pid 0x0007
```

On Windows `pyusb` needs x64 `libusb-1.0.dll` (in PATH) and the WinUSB driver
for `1209:0007`; on Linux use `sudo`/udev rules. Expected output for Arduino
Nano (ATmega328P): signature `1E 95 0F`, `TARGET ATmega328P DETECTED`.

Verified on Arduino Nano (ATmega328P, 5 V with a 1 kOhm / 2 kOhm divider on
MISO) on Windows via WinUSB + pyusb (`avrisp_probe.py`):

- signature `1E 95 0F` (classic AVR `READ SIGNATURE BYTE` command
  `30 00 <addr> 00`), fuses low/high/ext `FF/DA/FD`, lock `FF`;
- full 32 KiB flash backup, `CHIP_ERASE_ISP` (`AC 80 00 00`), page
  programming (128-byte pages, `PROG_MODE=0x91`, commit page), pattern
  readback verify, and full restore of the original 32 KiB flash with
  byte-for-byte verification — all passed.

The simulator smoke firmware (all `tests/hardware/*/avrisp`) and
`tools/host/avrisp_smoke.py` model the classic AVR ISP commands: READ
SIGNATURE `30 00 <addr> 00`, CHIP ERASE `AC 80 00 00`, READ CALIBRATION
`38 00 00 00`, and the Enter Programming Mode `0x53` acknowledge on the 3rd
SPI byte (so a host using PollIndex=3/PollValue=0x53 succeeds).

For a full programming check the target flash can be read, programmed and
verified through the same V2 commands (`LOAD_ADDRESS`, `PROGRAM_FLASH_ISP`,
`READ_FLASH_ISP`); remember that chip erase removes the Arduino bootloader.
