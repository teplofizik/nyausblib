# CMSIS-DAP

Функция `nyausb::cmsis_dap` реализует USB-интерфейс CMSIS-DAP (HID v1) для
отладочного пробника SWD/JTAG. Исходники: `src/functions/cmsis_dap/cmsis_dap.c`,
публичный API — `include/nyausb/cmsis_dap.h`. Функция переносимая: использует
только публичный API ядра, а физический уровень SWD/JTAG вынесен в колбэки
приложения, поэтому подходит для любого бэкенда nyausb.

## Интерфейс

| Сущность | Значение |
|---|---|
| Interface | 1 интерфейс, HID class `0x03`, subclass/protocol 0 |
| HID descriptor | 9 байт, HID 1.11, один report descriptor |
| Report descriptor | vendor page `0xFF00`; 64-байтный Input, 64-байтный Output, 1-байтный Feature (report ID 0) |
| Interrupt IN | 64 байта, `interval` (по умолчанию 1 мс) |
| Interrupt OUT | 64 байта, `interval` (по умолчанию 1 мс) |

Родной VID:PID прототипа CMSIS-DAP (mbed DAPLink): **`0D28:0204`**; строка
продукта должна содержать `CMSIS-DAP`, HID usage page `0xFF00`. Его
подхватывают OpenOCD, pyOCD, Keil MDK и ARM DS без указания VID/PID. В
тестовой прошивке `tests/hardware/esp32s3/cmsis_dap` используется
`1209:000F` (для OpenOCD — `cmsis_dap_vid_pid 0x1209 0x000f`).

Команды и ответы — стандартные 64-байтные пакеты CMSIS-DAP; ответ
дополняется нулями до 64 байт. Поддерживаются команды:

- `DAP_Info` (0x00) — vendor/product/serial/fw_version/device_vendor/
  device_name/capabilities/packet count=1/packet size=64; строки возвращаются
  с завершающим нулём (длина включает NUL);
- `DAP_HostStatus` (0x01, LED);
- `DAP_Connect` (0x02, autodetect/SWD/JTAG), `DAP_Disconnect` (0x03);
- `DAP_TransferConfigure` (0x04), `DAP_Transfer` (0x05),
  `DAP_TransferBlock` (0x06), `DAP_TransferAbort` (0x07),
  `DAP_WriteABORT` (0x08) — для SWD и JTAG, включая posted AP reads,
  `MATCH_VALUE`/`MATCH_MASK` и повторы при `WAIT`;
- `DAP_Delay` (0x09), `DAP_ResetTarget` (0x0A);
- `DAP_SWJ_Pins` (0x10, с ожиданием по маске), `DAP_SWJ_Clock` (0x11),
  `DAP_SWJ_Sequence` (0x12), `DAP_SWD_Configure` (0x13);
- `DAP_JTAG_Sequence` (0x14), `DAP_JTAG_Configure` (0x15),
  `DAP_JTAG_IDCODE` (0x16).

Неизвестная команда возвращает пакет из одного байта `0xFF`. HID class-
запросы: `GET_REPORT`/`SET_REPORT` (feature report 1 байт и output report через
control), `GET_IDLE`/`SET_IDLE`, `GET_PROTOCOL`/`SET_PROTOCOL`.

## Конфигурация

```c
typedef struct nyausb_cmsis_dap_config {
    nyausb_rom_t vendor;           /* по умолчанию "nyausb" */
    nyausb_rom_t product;          /* по умолчанию "CMSIS-DAP" */
    nyausb_rom_t serial;           /* по умолчанию "0000" */
    nyausb_rom_t fw_version;       /* по умолчанию "1.0" */
    nyausb_rom_t device_vendor;    /* опционально (фиксированная цель) */
    nyausb_rom_t device_name;      /* опционально (фиксированная цель) */
    nyausb_rom_t interface_string; /* опционально */
    uint8_t capabilities;          /* 0 = авто по колбэкам, иначе CAP_SWD/CAP_JTAG */
    uint8_t jtag_dev_count;        /* максимум JTAG-устройств, 0 -> 1, <= 8 */
    uint8_t interval;              /* 0 -> 1 мс */
} nyausb_cmsis_dap_config_t;
```

`capabilities` автоматически маскируется доступными колбэками: SWD-бит
требует `connect`, `set_pins`, `set_clock`, `swj_sequence`, `swd_transfer`;
JTAG-бит — `connect` и всех `jtag_*` колбэков. Если ни один режим недоступен,
`nyausb_init()` завершается ошибкой.

## Колбэки

```c
typedef struct nyausb_cmsis_dap_callbacks {
    uint8_t (*connect)(dap, user, uint8_t port);          /* 0/1/2 -> выбранный порт */
    uint8_t (*set_pins)(dap, user, uint8_t value, uint8_t select);
    nyausb_status_t (*set_clock)(dap, user, uint32_t hz);
    void (*swj_sequence)(dap, user, uint32_t count, const uint8_t *data);
    uint8_t (*swd_transfer)(dap, user, uint32_t request, uint32_t *data);
    void (*swd_configure)(dap, user, uint8_t turnaround, bool data_phase);
    void (*jtag_sequence)(dap, user, uint8_t info, const uint8_t *tdi, uint8_t *tdo);
    void (*jtag_ir)(dap, user, uint32_t ir);
    uint32_t (*jtag_idcode)(dap, user);
    void (*jtag_write_abort)(dap, user, uint32_t data);
    uint8_t (*jtag_transfer)(dap, user, uint32_t request, uint32_t *data);
    void (*delay_us)(dap, user, uint32_t us);
    void (*led)(dap, user, uint8_t led, bool on);
    uint8_t (*reset_target)(dap, user);
} nyausb_cmsis_dap_callbacks_t;
```

Биты пинов и запросов/ответов SWD/JTAG совпадают с CMSIS-DAP
(`NYAUSB_CMSIS_DAP_PIN_*`, `NYAUSB_CMSIS_DAP_XFER_*`,
`NYAUSB_CMSIS_DAP_ACK_*` в заголовке). `swd_transfer`/`jtag_transfer`
возвращают `NYAUSB_CMSIS_DAP_ACK_OK/WAIT/FAULT/ERROR`; для записи `data`
указывает на входное слово, для чтения — куда сохранить результат (`NULL`
допустим для posted AP read). `swj_sequence` сдвигает `count` бит LSB-first
(`count == 0` в команде означает 256). `delay_us` используется для
`DAP_Delay` и ожидания в `DAP_SWJ_Pins`.

## Пример

```c
static nyausb_cmsis_dap_t dap;
static nyausb_device_t dev;

nyausb_cmsis_dap_config_t dc;
memset(&dc, 0, sizeof(dc));
dc.vendor = nyausb_rom_ram("nyausb", 6);
dc.product = nyausb_rom_ram("nyausb CMSIS-DAP", 16);
dc.serial = nyausb_rom_ram("DAP0001", 7);
dc.fw_version = nyausb_rom_ram("1.0", 3);
dc.jtag_dev_count = 4;

nyausb_cmsis_dap_callbacks_t cb;
memset(&cb, 0, sizeof(cb));
cb.connect = board_swj_connect;      /* PA11/PA12/... -> SWD/JTAG/off */
cb.set_pins = board_swj_write_pins;
cb.set_clock = board_swj_set_clock;
cb.swj_sequence = board_swj_sequence;
cb.swd_transfer = board_swd_transfer; /* битбанг или аппаратный SWD */
cb.delay_us = board_delay_us;
nyausb_cmsis_dap_init(&dap, &app, &dc, &cb);

nyausb_function_t *fns[] = { &dap.function };
nyausb_init(&dev, &backend, &dev_cfg, fns, 1u);
nyausb_set_connected(&dev, true);
/* в главном цикле: nyausb_task(&dev); */
```

## Ограничения

- CMSIS-DAP **HID v1** (Full Speed, 64-байтные пакеты), не WinUSB v2;
  SWO/UART-команды и Queue/ExecuteCommands не реализованы;
- буферизация одного запроса/ответа (`DAP_Info` packet count = 1);
- физический SWD/JTAG (тайминг, turnaround, направление SWDIO) реализует
  приложение в колбэках; функция не навязывает конкретные GPIO или частоту;
- для `DAP_ResetTarget` без колбэка `reset_target` возвращается статус 0
  (нет специальной последовательности сброса).

## Тесты

`tests/host/test_cmsis_dap.c` (CTest `nyausb.cmsis_dap`) проверяет
дескрипторы и перечисление, HID control-запросы, `DAP_Info`/`Connect`/
`Disconnect`/LED, SWJ/SWD-команды (включая `WAIT`-retry, posted AP read,
`TransferBlock`) и JTAG-команды через mock-транспорт.

## Аппаратная проверка (ESP32-S3)

`tests/hardware/esp32s3/cmsis_dap` — CMSIS-DAP HID v1 на ESP32-S3
(`1209:000F`, serial `ESP32S3-DAP`), SWD на GPIO: SWCLK=GPIO4, SWDIO=GPIO5,
nRESET=GPIO6 (open-drain), плюс зарезервированные TDI=GPIO7, TDO=GPIO15,
nTRST=GPIO16. Прошивка перечисляется как HID-устройство; smoke-проверка через
`hidapi` (DAP_Info, Connect SWD, SWJ_Clock, SWJ_Sequence, SWJ_Pins,
Disconnect) проходит.

Проверено на STM32G030 (Cortex-M0+ r0p1):
- line reset + JTAG-to-SWD, `DPIDR = 0x0BC11477`;
- чтение/запись `DP CTRL/STAT`, включая power-up `0x50000000 -> 0xF0000040`
  (`CDBGPWRUPREQ/ACK`, `CSYSPWRUPREQ/ACK`);
- AP-доступ: `AP IDR = 0x04770031`, `AP CSW = 0x03000052`/`0x03000040`,
  запись `TAR`, чтение `DRW` (память flash с `0x08000000` возвращает
  `0x20000678`);
- OpenOCD 0.12 (`-f interface/cmsis-dap.cfg -c "cmsis_dap_vid_pid
  0x1209 0x000f" -c "transport select swd"`) выполняет `init`, `halt`,
  `reg`, `mdw`, `resume`, `reset halt` (через SYSRESETREQ) и
  `dump_image` flash (`0x4000` байт); серия из 10 циклов
  `init/halt/mdw/resume` проходит без ошибок;
- запись/стирание flash проверены в пустом хвосте прошивки
  (`0x08007800`, последняя страница 2 КБ): `flash write_image erase`,
  `flash verify_image`, обратное чтение `dump_image` совпало с образом,
  `flash erase_sector 0 15 15` вернул страницу в состояние `0xFF`;
- nRESET на GPIO6 работает: импульс через `DAP_SWJ_Pins` устанавливает
  `PINRSTF` в `RCC_CSR` (после предварительного сброса флагов через `RMVF`);
- `connect_assert_srst` (удержание NRST низким во время подключения) пока
  не работает: при удержании nRESET низким чтение DPIDR возвращает
  невалидный `0xFC0E001B`; используйте обычное подключение и `reset halt`
  через SYSRESETREQ.

Битбанг SWD выполняет тактирование с приостановленным планировщиком
(`vTaskSuspendAll`), фактическая частота SWCLK ограничена ~500 кГц
(независимо от запрошенной OpenOCD частоты). Сборка/прошивка:
`pio run -d tests/hardware/esp32s3/cmsis_dap -e esp32s3 [-t upload]`
(плата с 8 МБ flash, UART CH343 COM95).
