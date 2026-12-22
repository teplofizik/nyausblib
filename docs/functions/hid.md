# HID

Функция `nyausb::hid` реализует USB Human Interface Device (HID 1.11) на
одном интерфейсе. Исходник: `src/functions/hid/hid.c`, публичный API —
`include/nyausb/hid.h`.

Функция переносимая: использует только API ядра и не зависит от контроллера
или платформы. Report descriptor задаётся приложением как `nyausb_rom_t`
(подходит для RAM, flash и AVR `PROGMEM`).

## Интерфейс и эндпоинты

| Элемент | Значение |
|---|---|
| Interface | class `0x03` HID, subclass/protocol из конфигурации |
| HID descriptor | 9 байт (`bcdHID = 1.11`, один report descriptor) |
| Report descriptor | `config.report_desc` (ROM-источник, длина `wDescriptorLength`) |
| Interrupt IN | `config.in_max_packet` байт, `config.interval` (0 → 10 мс) |
| Interrupt OUT | опционально, если `config.out_max_packet != 0`; тот же интервал |

Функция занимает один интерфейс; HID не использует IAD. При необходимости
несколько HID-устройств (например, клавиатура + мышь) собираются как
несколько экземпляров функции в составном устройстве.

## Конфигурация

```c
typedef struct nyausb_hid_config {
    nyausb_rom_t report_desc;      /* обязательно: size > 0, read != NULL */
    nyausb_rom_t interface_string; /* необязательная строка интерфейса */
    uint8_t subclass;              /* 0 = none, 1 = boot */
    uint8_t protocol;              /* 0 = none, 1 = keyboard, 2 = mouse */
    uint8_t in_max_packet;         /* 1..64 и <= NYAUSB_HID_IN_BUFFER_SIZE */
    uint8_t out_max_packet;        /* 0 = без OUT, иначе 1..64 */
    uint8_t interval;              /* 0 -> 10 мс */
    uint8_t country_code;          /* bCountryCode */
} nyausb_hid_config_t;
```

Ограничения проверяются в `describe()`: пустой report descriptor, нулевой или
слишком большой packet size, неверные subclass/protocol (boot protocol
допустим только при `subclass = 1`) возвращают ошибку инициализации.

Размеры внутренних буферов задаются в `include/nyausb/config.h`:

- `NYAUSB_HID_CTRL_BUFFER_SIZE` (по умолчанию 64) — data stage для
  `SET_REPORT` / `GET_REPORT`;
- `NYAUSB_HID_IN_BUFFER_SIZE` (64) — staging входного interrupt IN отчёта;
- `NYAUSB_HID_OUT_BUFFER_SIZE` (64) — буфер interrupt OUT отчёта.

Для простого HID на AVR можно уменьшить буферы до 8 байт через compile
definitions.

## Инициализация

```c
static nyausb_hid_t hid;
static nyausb_device_t dev;

static const uint8_t report_desc[] = { /* ... HID report descriptor ... */ };

nyausb_hid_config_t hc;
memset(&hc, 0, sizeof(hc));
hc.report_desc = nyausb_rom_ram(report_desc, sizeof(report_desc));
hc.subclass = NYAUSB_HID_SUBCLASS_BOOT;
hc.protocol = NYAUSB_HID_PROTOCOL_KEYBOARD;
hc.in_max_packet = 8;
hc.out_max_packet = 8; /* опционально, например LED-отчёты */
hc.interval = 10;

nyausb_hid_callbacks_t hcb;
memset(&hcb, 0, sizeof(hcb));
hcb.in_done = on_in_done;
hcb.out_ready = on_out_ready;
hcb.get_report = on_get_report; /* опционально */
hcb.set_report = on_set_report; /* опционально */
nyausb_hid_init(&hid, &app_ctx, &hc, &hcb);

nyausb_function_t *functions[] = { &hid.function };
nyausb_init(&dev, &backend, &device_cfg, functions, 1u);
nyausb_set_connected(&dev, true);
```

## API

| Функция | Назначение |
|---|---|
| `nyausb_hid_init(hid, user, config, callbacks)` | Инициализация объекта функции до `nyausb_init()`; `config` и `callbacks` копируются (`callbacks` может быть `NULL`) |
| `nyausb_hid_write(hid, data, len)` | Отправить один входной отчёт (копируется во внутренний буфер). `NYAUSB_OK` — принят; `NYAUSB_ERR_BUSY` — предыдущий ещё в полёте; `NYAUSB_ERR_STATE` — устройство не сконфигурировано; `NYAUSB_ERR_INVALID` — неверная длина/указатель |
| `nyausb_hid_is_configured(hid)` | true между `configured(true)` и `configured(false)`/reset |
| `nyausb_hid_in_busy(hid)` | true, пока входной отчёт в полёте |
| `nyausb_hid_idle(hid)` | Текущий idle rate (единицы 4 мс, 0 — бесконечно) |
| `nyausb_hid_protocol(hid)` | Текущий протокол: 0 — boot, 1 — report |

Колбэки (`nyausb_hid_callbacks_t`):

- `in_done(hid, user, status, transferred)` — завершение interrupt IN
  (`status` — `NYAUSB_XFER_*`);
- `out_ready(hid, user, data, len)` — получен выходной отчёт на interrupt OUT;
- `get_report(hid, user, report_type, report_id, buf, max_len)` — заполнить
  `buf` (≤ `max_len` байт) и вернуть длину; без callback `GET_REPORT` → STALL;
- `set_report(hid, user, report_type, report_id, data, len)` — получен
  control `SET_REPORT`; без callback `SET_REPORT` → STALL.

После завершения `OUT`-отчёта (кроме `STALL`) функция автоматически
перевзводит interrupt OUT; после `SET_FEATURE(ENDPOINT_HALT)` —
перевзводит после `CLEAR_FEATURE`. При конфигурировании/сбросе `idle`
сбрасывается в 0, `protocol` — в 1 (Report Protocol).

## Class-запросы

`GET_DESCRIPTOR` для HID-дескриптора (`0x21`) и report descriptor (`0x22`) —
это **standard** interface-запрос (`bmRequestType = 0x81`, `wValue` =
`0x2100` / `0x2200`, `wIndex` = номер интерфейса), как указано в HID 1.11
§7.1.1. Ядро маршрутизирует его в `hid_control`.

Остальные запросы — class interface (`bmRequestType = 0xA1` IN / `0x21` OUT):

| bRequest | Направление | Поведение |
|---|---|---|
| `0x01` `GET_REPORT` | IN | `wValue` = report type (1 input, 2 output, 3 feature) + report ID; вызывает `get_report` |
| `0x02` `GET_IDLE` | IN | Возвращает 1 байт `idle` |
| `0x03` `GET_PROTOCOL` | IN | Только boot-интерфейс; возвращает `protocol` (1 байт) |
| `0x09` `SET_REPORT` | OUT | `wValue` = type + ID, data stage 1..`NYAUSB_HID_CTRL_BUFFER_SIZE`; вызывает `set_report` |
| `0x0A` `SET_IDLE` | без данных | `idle = wValue >> 8` |
| `0x0B` `SET_PROTOCOL` | без данных | Только boot-интерфейс; `wValue` 0/1 |

Неизвестные запросы, неверный интерфейс/тип/индекс, неверные report type,
слишком длинный `SET_REPORT`, короткий data stage или отсутствие
соответствующего callback приводят к STALL на EP0.

## Ограничения

- Один входной отчёт в полёте; несколько отчётов подряд — по `in_done` или
  опросу `nyausb_hid_in_busy()`.
- Один интерфейс и один report descriptor; Report ID не интерпретируются
  функцией (приложение само формирует/разбирает отчёты, включая Report ID в
  данных).
- `idle` только хранится и отдаётся по `GET_IDLE`; периодическая отправка
  отчётов по idle rate — задача приложения.
- `GET_REPORT`/`SET_REPORT` требуют колбэков; без них STALL.
- ISO и HID boot-протоколы клавиатуры/мыши поддерживаются только на уровне
  дескрипторов/запросов; преобразование отчётов boot/report выполняет
  приложение.
- Максимальный размер пакета — 64 байта (ограничение текущих бэкендов и
  буферов по умолчанию).

## Проверка

- Host-тесты: `tests/host/test_hid.c`, CTest-имя `nyausb.hid` (8 сценариев:
  дескрипторы/перечисление, in-only + строка, невалидные конфиги,
  class-запросы, IN-отчёты, OUT-отчёты + halt/clear, non-boot protocol STALL,
  composite из двух HID).
- Hardware smoke: `tests/hardware/esp32s3/hid` (vendor-defined HID
  `1209:0004`, 8-байтные Input/Output/Feature без Report ID, эхо OUT→IN и
  Feature GET/SET) + `tools/host/hid_smoke.py` (Windows HID API через
  `ctypes`/`hid.dll`). Проверено на ESP32-S3: открытие HID-коллекции,
  `HidD_SetFeature`/`HidD_GetFeature`, `WriteFile` → interrupt OUT → эхо →
  `ReadFile` (interrupt IN) — 0 ошибок.
- Дополнительно HID прошёл на ESP32-S3 после исправления standard
  `GET_DESCRIPTOR` (`0x81`): Windows HID-драйвер успешно запускает устройство
  (`USB\VID_1209&PID_0004`, HIDClass, `CM_PROB_NONE`).

### Hardware smoke на CH32V307 (Raspberry Pi)

`tests/hardware/wch32v307/hid` (`1209:0004`, product `nyausb HID`, serial
`WCH32V307-HID`) — vendor-defined HID с 8-байтными Input/Output/Feature
отчётами без Report ID: Output-отчёт, принятый на interrupt OUT, ставится
в очередь и отправляется обратно как Input; Feature-отчёт хранится в
памяти и отдаётся/обновляется через `GET_REPORT`/`SET_REPORT`
(`report_type = Feature`). Начальный Feature — `10 11 12 13 14 15 16 17`.
Сборка: text 14636, data 28, bss 4060.

Проверено на Raspberry Pi (Raspberry Pi OS, kernel 6.18, aarch64):
Linux `hid-generic` создаёт `/dev/hidraw0` (`HID_NAME=nyausb nyausb HID`,
`HID_UNIQ=WCH32V307-HID`). Python-тест через `/dev/hidraw0`:

- `HIDIOCGFEATURE`/`HIDIOCSFEATURE` с 9-байтным буфером (report ID `0` +
  8 байт данных; для unnumbered отчёта Linux hidraw требует префикс ID):
  начальный GET — `00 10 11 12 13 14 15 16 17`; SET
  `00 A0 A1 A2 A3 A4 A5 A6 A7` → GET возвращает те же байты;
- `write()` Output-отчёта `01 02 03 04 05 06 07 08` → `read()` Input-отчёта
  возвращает `01 02 03 04 05 06 07 08` — `HID TEST PASS`.

Те же проверки HID на ESP32-S3 (`tests/hardware/esp32s3/hid`, `1209:0004`,
serial `ESP32S3-HID`) пройдены на Raspberry Pi через `/dev/hidraw0`
(`HID TEST PASS`), а также на Windows через `tools/host/hid_smoke.py`
(feature SET/GET, эхо OUT→IN, 0 ошибок).

HID на STM32F4 (`tests/hardware/stm32f4/hid`, `1209:0004`, serial
`STM32F4-HID`, сборка text 18604, data 36, bss 27360) также проверен на
Raspberry Pi через `/dev/hidraw0` — `HID TEST PASS`.

HID на STM32F1 (`tests/hardware/stm32f1/hid`, `1209:0004`, serial
`STM32F1-HID`, сборка text 15256, data 24, bss 4948) проверен на Raspberry Pi
через `/dev/hidraw0` — `HID TEST PASS`.

HID на AVR/ATmega32U4 (`tests/hardware/avr/hid`, `1209:0004`, serial
`ATmega32U4-HID`, сборка text 16876, data 76, bss 601 → 677 Б RAM) проверен
на Windows через `tools/host/hid_smoke.py` (0 ошибок) и на Raspberry Pi
через `/dev/hidraw0` (`HID TEST PASS`). HID-буферы уменьшены до 8 байт;
строки и report descriptor находятся в PROGMEM.
