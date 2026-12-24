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
DAP_SWJ_Sequence, DAP_SWJ_Pins, DAP_Disconnect) проходит.

Проверено на STM32G030 (Cortex-M0+ r0p1):
- `DPIDR = 0x0BC11477`, `DP CTRL/STAT` читается и пишется, включая
  power-up `0x50000000 -> 0xF0000040`;
- AP-доступ: `AP IDR = 0x04770031`, `AP CSW = 0x03000052`/`0x03000040`,
  запись `TAR` и чтение `DRW` (flash `0x08000000` -> `0x20000678`);
- OpenOCD 0.12 (`interface/cmsis-dap.cfg`, `cmsis_dap_vid_pid 0x1209 0x000f`,
  `transport select swd`) выполняет `init`, `halt`, `reg`, `mdw`, `resume`,
  `reset halt` (SYSRESETREQ) и `dump_image` flash; 10 повторных циклов
  `init/halt/mdw/resume` проходят без ошибок;
- запись/стирание flash проверены в пустом хвосте (`0x08007800`, последняя
  страница 2 КБ): `flash write_image erase`, `flash verify_image`, обратное
  чтение совпало с записанным образом, `flash erase_sector 0 15 15` вернул
  страницу в `0xFF`;
- nRESET на GPIO6 работает (импульс через `DAP_SWJ_Pins` выставляет
  `PINRSTF` в `RCC_CSR`), но `connect_assert_srst` с удержанием NRST низким
  пока не работает: при NRST=0 чтение DPIDR возвращает невалидный
  `0xFC0E001B` — используйте обычное подключение и `reset halt`.

Битбанг SWD работает с приостановленным планировщиком (`vTaskSuspendAll`),
фактическая частота SWCLK ограничена ~500 кГц (OpenOCD может запрашивать
большую, она не превышается).
