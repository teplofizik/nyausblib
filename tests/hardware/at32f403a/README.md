# AT32F403ACGU7 (Black Pill) hardware tests

Firmware projects for the AT32F403A USB FS device backend
(`port/soc/at32f403a/nyausb_backend_at32f403a.[ch]`, shared controller layer
`port/controller/stm32_usb_fs/` in STM32F1-compatible PMA mode).

- `conformance/` — `1209:0002`, serial `AT32F403A-CONF`
- `cdc_acm/` — `1209:0001`, serial `AT32F403A-CDC`

## Build

Requires the Artery `AT32F403A_407_Firmware_Library` checkout (only
`libraries/cmsis/cm4/{core_support,device_support}` and
`libraries/drivers/inc` headers are used; driver `.c` files are not compiled)
and `arm-none-eabi-gcc`:

```sh
cmake -S tests/hardware/at32f403a/conformance -B build-at32f403a -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/tests/hardware/at32f403a/cmake/gcc-arm-none-eabi.cmake \
  -DAT32_CUBE_DIR=<path-to-AT32F403A_407_Firmware_Library>
cmake --build build-at32f403a
```

A minimal `at32f403a_407_conf.h` is provided in `inc/` (it defines
`HICK_VALUE`/`HEXT_VALUE` and pulls the peripheral headers needed by the CMSIS
system file and the nyausb glue). The backend uses internal **HICK 48 MHz +
ACC** for USB, so the external crystal is not needed.

## Flash via built-in USB DFU

The board has the Artery USB DFU bootloader. Enter DFU mode by holding
BOOT0/KEY while resetting or powering the board; it enumerates as
`2e3c:df11` ("AT32 DFU"). Check with:

```sh
dfu-util -l
```

Flash (example for conformance):

```sh
dfu-util -d 2e3c:df11 -a 0 -s 0x08000000:leave \
  -D build-at32f403a/nyausb_at32f403a_conformance.bin
```

On Windows the `dfu-util` bundle in
`C:\Users\sonkin\Documents\LINUX_PULT\dfu\dfu-util-0.9-win64\` can be used
(`dfu-util-static.exe` or `dfu-util.exe`; x64 `libusb-1.0.dll` is next to it).

After flashing, the device re-enumerates as `1209:0002` (conformance) or
`1209:0001` (CDC):

```sh
python tools/host/conformance_usb.py --vid 0x1209 --pid 0x0002
python tools/host/cdc_echo.py --vid 0x1209 --pid 0x0001
```

## Status

Verified on AT32F403ACGU7 Black Pill:

- conformance firmware (`1209:0002`, `AT32F403A-CONF`): `conformance_usb.py`
  9/9, 0 failures;
- CDC firmware (`1209:0001`, `AT32F403A-CDC`): `cdc_echo.py` 4/4
  (13/64/100/300 bytes).

Firmware is flashed via the built-in USB DFU bootloader (`2e3c:df11`); ST-Link
is not required.
