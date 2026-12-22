# ESP32-S3 CMSIS-DAP (SWD) firmware

Прошивка CMSIS-DAP HID v1 на ESP32-S3 (`1209:000F`, serial `ESP32S3-DAP`,
`nyausb::cmsis_dap`) с битбангом SWD на GPIO.

## Пины

| Сигнал CMSIS-DAP | GPIO ESP32-S3 |
|---|---|
| SWCLK / TCK | GPIO4 |
| SWDIO / TMS | GPIO5 (pull-up) |
| nRESET | GPIO6 (open-drain, pull-up) |
| TDI | GPIO7 (зарезервирован) |
| TDO | GPIO15 (зарезервирован) |
| nTRST | GPIO16 (зарезервирован) |

Сейчас включён только SWD-транспорт (без JTAG/SWO/UART). nRESET можно не
подключать, если сброс цели не требуется; SWDIO/SWCLK обязательны, GND общий.

## Сборка и прошивка

```sh
pio run -d tests/hardware/esp32s3/cmsis_dap -e esp32s3
pio run -d tests/hardware/esp32s3/cmsis_dap -e esp32s3 -t upload
```

`platformio.ini` настроен на UART CH343 (`COM95`, 8 МБ flash); при другом
порте укажите `--upload-port COMxx` или поправьте `upload_port`.

## Проверка

Устройство перечисляется Windows как HID (`1209:000F`, usage page `0xFF00`).
Smoke-проверка через `hidapi` (DAP_Info, DAP_Connect SWD, DAP_SWJ_Clock,
DAP_SWJ_Sequence, DAP_SWJ_Pins, DAP_Disconnect) проходит. С подключённой
целью проверено реальное чтение по SWD: `DP IDCODE = 0x2BA01477`,
`DP CTRL/STAT = 0xF0000040`, `AP IDR = 0x24770011` (Cortex-M4 AHB-AP),
`AP CSW = 0x23000040`. OpenOCD 0.12 подключается через
`interface/cmsis-dap.cfg` (`cmsis_dap_vid_pid 0x1209 0x000f`,
`transport select swd`), выполняет halt/resume и чтение flash цели;
подключённая цель определена как AT32F403A с прошивкой `AT32F403A-CDC`.
