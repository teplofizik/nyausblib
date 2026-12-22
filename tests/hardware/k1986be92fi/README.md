# K1986BE92FI (MDR1211FI) hardware tests

Firmware projects for the K1986BE92FI USB FS device backend
(`port/soc/k1986be92fi/nyausb_backend_k1986be92fi.[ch]`, own controller layer
`port/controller/milandr_usb/` for the Milandr MDR USB controller).

- `conformance/` - `1209:0002`, serial `K1986BE92FI-CONF`
- `cdc_acm/` - `1209:0001`, serial `K1986BE92FI-CDC`

## Build

Requires the CMSIS/SPL headers and startup for K1986VE9xI/MDR32F9Q2I
(`Drivers/CMSIS`, `Drivers/SPL/inc`, `Startup/startup_gcc_MDR32F9Q2I.s`
and `Drivers/CMSIS/DeviceSupport/startup/system_K1986VE9xI.c`) and
`arm-none-eabi-gcc`. `MDR32_CUBE_DIR` points to the `common` directory of
the Milandr K1986BE92FI USB examples (`aroum/K1986BE92FI-Mini_usb_examples`):

```sh
cmake -S tests/hardware/k1986be92fi/conformance -B build-k1986 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/tests/hardware/k1986be92fi/cmake/gcc-arm-none-eabi.cmake \
  -DMDR32_CUBE_DIR=<path-to-common>
cmake --build build-k1986
```

The backend clocks USB from **HSE 8 MHz x6 = 48 MHz** through `USB_PLL`
(CPU stays on HSI 8 MHz), so an 8 MHz crystal is required. The linker script
`MDR32F9Q2I.ld` describes 128K flash / 32K RAM.

## Flash via OpenOCD (CMSIS-DAP / ST-Link)

Target config is `target/mdr32f9q2i.cfg` (flash driver `mdr`,
`0x08000000`, 128K). With a CMSIS-DAP probe:

```sh
openocd -f interface/cmsis-dap.cfg \
  -c "transport select swd" -f target/mdr32f9q2i.cfg \
  -c "program build-k1986/nyausb_k1986be92fi_conformance.bin 0x08000000 verify reset exit"
```

With ST-Link use `-f interface/stlink.cfg` instead. After reflashing, Windows
may start the driver on the first enumeration attempt before the device is
ready; run `openocd ... -f target/mdr32f9q2i.cfg -c "init" -c "reset run" -c exit`
(or replug USB) to force a clean re-enumeration.

Host tests:

```sh
python tools/host/conformance_usb.py --vid 0x1209 --pid 0x0002
python tools/host/cdc_echo.py --vid 0x1209 --pid 0x0001
```

On Windows `conformance_usb.py` needs a x64 `libusb-1.0.dll` and the
device bound to WinUSB; `cdc_echo.py` uses the built-in `usbser` driver.

## Status

Verified on K1986BE92FI-Mini (MDR1211FI) via CMSIS-DAP:

- conformance firmware (`1209:0002`, `K1986BE92FI-CONF`):
  `conformance_usb.py` 9/9, 0 failures;
- CDC firmware (`1209:0001`, `K1986BE92FI-CDC`): `cdc_echo.py` 4/4
  (13/64/100/300 bytes).

Limitations of the controller layer: SEP0 is control EP0, SEP1..SEP3 give
three non-control endpoints (no isochronous, 64-byte packets).

## Notes on the MDR USB controller

- Registers are accessed through the SPL `MDR_USB` layout; `CTRL`, `HSCR`,
  `SC`, `SIM` use set/clear half-word masks (`USB_SFR_SET`), `SIS` is
  cleared by writing ones.
- `SCTDONE` is a shared flag: the ISR latches endpoints whose `EPRDY`
  dropped and the task context re-scans `EPRDY` in `pump()`, so a lost
  `SCTDONE` edge cannot drop a completion.
- IN endpoints use a software data toggle (`EPDATASEQ` written before each
  packet); OUT endpoints leave `EPDATASEQ` to hardware and only re-arm
  `EPRDY`, matching the Milandr SPL library.
- Halting an endpoint replies `EPSSTALL | EPRDY` and re-arms the STALL on
  every new host transaction until `CLEAR_FEATURE(HALT)`.
