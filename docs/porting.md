# Руководство по портированию бэкенда

Документ описывает контракт бэкенда, порядок написания нового порта и
использование conformance-набора для проверки контроллера/бэкенда.

## 1. Что пишется для новой платформы

Для нового контроллера пишется только бэкенд (и, при необходимости, SoC-обвязка):

- реализация `nyausb_backend_ops_t` из `include/nyausb/backend.h`;
- платформенная инициализация: часы, PHY, пины, прерывания, FIFO/DPRAM;
- при необходимости — обёртка для системы сборки (ESP-IDF компонент,
  PlatformIO и т.п.).

Ядро, функции и conformance-девайс не меняются. Если для интеграции
потребовалось менять ядро или функцию — это повод пересмотреть границу
бэкенда, а не обходить её.

## 2. Контракт бэкенда

### 2.1. Жизненный цикл

- `init(ctx)` — инициализация контроллера. Вызывается из `nyausb_init()`.
- `info(ctx, info)` — вернуть capabilities и `ep0_max_packet` (8/16/32/64).
  В MVP обязательна `NYAUSB_BACKEND_CAP_FULL_SPEED`.
- `set_connected(ctx, connected)` — подключение/отключение (pull-up или soft
  connect).
- `deinit(ctx)` — деинициализация.

После `init` бэкенд не должен быть подключён к шине до `set_connected(true)`.
Все выделенные эндпоинты освобождаются при `deinit`/сбросе состояния
контроллера.

### 2.2. События

События забираются ядром через `poll_event(ctx, &event)` в task-контексте:

- `NYAUSB_EVENT_RESET`;
- `NYAUSB_EVENT_SETUP` + 8 байт setup-пакета;
- `NYAUSB_EVENT_EP0_TX_DONE` — IN-пакет данных принят хостом;
- `NYAUSB_EVENT_EP0_RX_DONE` + длина — OUT-пакет данных принят устройством;
- `NYAUSB_EVENT_EP0_STATUS_DONE` — завершён status stage;
- `NYAUSB_EVENT_EP_COMPLETE` + адрес, статус (`NYAUSB_XFER_*`), число байт;
- `NYAUSB_EVENT_SOF` + номер кадра;
- `NYAUSB_EVENT_SUSPEND`, `NYAUSB_EVENT_RESUME`.

Правила:

- ISR только фиксирует события и минимальные данные (setup-пакет копируется в
  ISR). Ядро и функции из ISR не вызываются.
- Обязательные события не теряются и доставляются ровно один раз в правильном
  порядке. SOF-события могут объединяться (достаточно последнего кадра).
- Новый `SETUP` прерывает предыдущий control-трансфер: старые события EP0
  (`TX_DONE`, `RX_DONE`, `STATUS_DONE`) после него доставляться не должны.
- После `RESET` все незавершённые события EP0 и эндпоинтов считаются
  недействительными.

### 2.3. EP0

Ядро само ведёт control-трансфер и вызывает пакетные операции:

- `ep0_send_packet(data, len)` — отправить один IN-пакет данных (len ≤
  `ep0_max_packet`). Для нулевого data stage используется `len = 0`
  (zero-length data packet), после его `TX_DONE` ядро запросит status OUT.
- `ep0_recv_packet(buf, max_len)` — принять один OUT-пакет данных.
- `ep0_status_in()` — отправить zero-length IN (status stage).
- `ep0_status_out()` — принять zero-length OUT (status stage).
- `ep0_stall()` — засталить EP0 до следующего SETUP.

Бэкенд не разбирает запросы и не отвечает на них сам. Для `SET_ADDRESS`
ядро вызывает два опциональных хука:

- `set_address_prepare(addr)` — до отправки status IN; нужен контроллерам
  вроде DWC2, которые должны уже использовать новый адрес для следующей
  транзакции хоста (иначе следующий SETUP по новому адресу теряется);
- `set_address(addr)` — после `EP0_STATUS_DONE` (основной, обязательный хук).

Если `set_address_prepare` не задан (`NULL`), адрес применяется только в
`set_address()` после status stage (так работает виртуальный бэкенд).

### 2.4. Эндпоинты

- `ep_reserve(spec, &addr)` вызывается при сборке дескрипторов. Бэкенд
  проверяет возможность обслужить эндпоинт, выбирает свободный адрес
  (`bEndpointAddress`) и запоминает спецификацию; включать железо ещё не
  нужно.
- `ep_enable(addr)` / `ep_disable(addr)` — включение/выключение при
  конфигурации, смене alt setting, reset. `ep_disable` отменяет незавершённые
  трансферы, по ним не должно быть событий.
- `ep_start_xfer(addr, buf, len, flags)` — запуск одного трансфера целиком:
  разбиение на пакеты, data toggle, ZLP при флаге `NYAUSB_XFER_ZLP`.
  - `len = 64` и флаг ZLP: отправить 64 байта и затем zero-length пакет.
  - `len = 0` (buf может быть NULL): отправить/принять zero-length пакет.
  - Завершение — одно событие `NYAUSB_EVENT_EP_COMPLETE`.
  - Буфер остаётся валидным до завершения.
- `ep_set_stall(addr, stall)`:
  - `stall = true` отменяет незавершённый трансфер на эндпоинте; событие
    завершения по нему не доставляется;
  - `stall = false` снимает stall и сбрасывает data toggle; функция получает
    `ep_halt(ep, false)` и может снова запускать трансферы.
- На эндпоинте одновременно допустим один трансфер. Повторный запуск до
  завершения ядро не делает (возвращает `BUSY`).

### 2.5. Буферы, DMA и кэш

Базовый контракт принимает произвольные byte-буферы. Если контроллеру нужны
выровненные DMA-буферы или обслуживание кэша, бэкенд делает это внутри
(копирование/bounce-буфер, cache clean/invalidate). Оптимизация zero-copy —
отдельное расширение, не меняющее семантику.

## 3. Порядок написания бэкенда

1. **Определить контроллерный IP и SoC-обвязку.**  
   Например, DWC2 (ESP32-S3, STM32F4) — общий контроллерный код + обвязка
   часов/PHY/FIFO/IRQ; STM32F1 FSDEV, AVR USB, WCH USBFS/USBHS — отдельные
   бэкенды.

2. **Реализовать `init/info/deinit/set_connected`.**  
   Проверить, что контроллер выходит на шину и приходит `RESET`.

3. **Реализовать EP0-пакеты и события.**  
   Сначала добиться enumeration: `GET_DESCRIPTOR(DEVICE)`,
   `SET_ADDRESS`, `GET_DESCRIPTOR(CONFIGURATION)`, `SET_CONFIGURATION`.

4. **Реализовать `ep_reserve/enable/disable/start_xfer/set_stall`.**  
   Проверить bulk IN/OUT, ZLP, halt/clear, несколько эндпоинтов.

5. **Реализовать SOF и периодический interrupt IN.**  
   Для контроллеров без SOF или без interrupt-эндпоинтов
   conformance-сценарий периодического interrupt помечается как
   неподдерживаемый; ядро и функции при этом не меняются.

6. **Прогнать conformance-девайс на реальном ПК.**

7. **Собрать smoke-прошивку с CDC-ACM** и проверить работу со штатным
   драйвером ОС.

## 4. Conformance-девайс

Исходники: `tests/conformance/conformance_device.[ch]`. Цель CMake:
`nyausb::conformance_device` (только для тестов).

Устройство:

- один vendor-интерфейс (class `0xFF`, subclass/protocol 0);
- bulk OUT 64 байта, bulk IN 64 байта — loopback-эхо через кольцевой буфер
  512 байт;
- interrupt IN 8 байт, interval 8 — периодические уведомления по SOF;
- vendor-запросы (bmRequestType `0xC1` — IN, `0x41` — OUT, recipient =
  interface, `wIndex` = номер интерфейса).

### 4.1. Vendor-запросы

| bRequest | Название | Направление | Описание |
|---|---|---|---|
| `0x01` | `PING` | IN | 16-байтная подпись `NYAUSB-CONF-0001` |
| `0x02` | `SET_PAYLOAD` | OUT | принять до 256 байт; при успехе сохранить |
| `0x03` | `GET_PAYLOAD` | IN | вернуть последний принятый payload |
| `0x04` | `STALL` | любое | немедленный STALL |
| `0x06` | `READ_PATTERN` | IN | `wValue = N`, вернуть N байт шаблона |
| `0x07` | `SET_MODE` | без данных | установить `mode = wValue & 0x0003` |
| `0x08` | `GET_INFO` | IN | 16-байтная статистика |
| `0x09` | `REJECT_DATA` | OUT | принять data stage, затем STALL в `control_data` |
| `0x0A` | `BOOTLOADER` | без данных | необязательный hook `bootloader_hook` (вход в загрузчик); без hook — STALL |

Шаблон: `pattern(i) = (uint8_t)((i * 13 + 0x5A) & 0xFF)`, `i = 0..N-1`.

Режимы (`SET_MODE`):

- `0x0001` `DISCARD_RX` — принятые bulk OUT данные не попадают в эхо-очередь;
- `0x0002` `PERIODIC_INT` — на каждом SOF отправлять 8-байтное interrupt
  уведомление, если предыдущее завершено.

Interrupt-уведомление:

```text
[0]    0xC0
[1..2] счётчик (LE16), увеличивается после запуска каждой передачи
[3]    0x0F
[4..7] 0
```

`GET_INFO` (LE):

```text
[0]      версия (1)
[1]      0
[2..3]   mode
[4..5]   ctrl_len (длина последнего payload)
[6..7]   rx_count (байт в эхо-кольце)
[8..11]  ctrl_accept_count (число принятых SET_PAYLOAD)
[12..15] out_count (число успешных bulk OUT завершений)
```

### 4.2. Поведение echo/backpressure

- После конфигурации bulk OUT вооружён на 64 байта.
- Принятые данные складываются в кольцо 512 байт; функция сразу запускает
  bulk IN до 64 байт, если предыдущий IN не в полёте.
- Если после запуска IN в кольце остаётся ровно 64 байта и очередь
  опустошается, IN-трансфер получает флаг `NYAUSB_XFER_ZLP`.
- OUT перевзводится только если в кольце есть место под 64 байта. При
  заполнении кольца хост получает NAK (в libusb — таймаут transfer).
- После освобождения места (чтение IN) OUT снова вооружается.
- При `SET_FEATURE(ENDPOINT_HALT)` незавершённый трансфер отменяется; после
  `CLEAR_FEATURE(ENDPOINT_HALT)`:
  - для OUT — чтение перевзводится;
  - для IN — отправляется отложенная очередь (in-flight пакет при halt
    теряется, как и задано контрактом).

### 4.3. Проверка на ПК (виртуальный хост)

`tests/host/test_conformance.c` (CTest-имя `nyausb.conformance`) проверяет
этот протокол через виртуальный бэкенд/хост:

- дескрипторы и `PING`;
- `SET_PAYLOAD`/`GET_PAYLOAD`: 4, 200, 256 байт, multi-packet, ZLP, STALL,
  короткий и zero-length data stage;
- `READ_PATTERN`: 10 вариантов `N`/`wLength`;
- echo, ZLP-флаг, очередь, заполнение кольца (9 пакетов), NAK, слив;
- `DISCARD_RX`, периодический interrupt по SOF;
- halt/clear OUT и IN (включая отмену in-flight);
- reset и повторная конфигурация.

### 4.4. Проверка на железе

Для реального ПК используется `tools/host/conformance_usb.py` (Python +
pyusb). Прошивка должна собрать устройство с `nyausb::conformance_device` и
нужным бэкендом и вызывать `nyausb_task()` в главном цикле/задаче.

Скрипт:

- находит устройство по VID/PID (параметры `--vid`, `--pid`);
- читает конфигурацию и сам определяет номера интерфейса и адреса
  bulk OUT / bulk IN / interrupt IN (опираясь на типы и направления
  эндпоинтов);
- выполняет те же группы проверок, что и C-тест;
- печатает отчёт и возвращает ненулевой код при ошибке.

### 4.5. Smoke-проверка CDC-ACM

Для прошивок `tests/hardware/<soc>/cdc_acm` используется общий скрипт
`tools/host/cdc_echo.py` (Python + pyserial). Он находит COM-порт по
VID/PID (`--vid 0x1209 --pid 0x0001`) или принимает `--port`, отправляет
шаблоны 13/64/100/300 байт (`--sizes`) и сверяет эхо. Возвращает ненулевой
код при расхождении. Проверено на ESP32-S3, ESP32-S2, STM32F411 и ATmega32U4.

### 4.6. Smoke-проверка HID

Для прошивок `tests/hardware/<soc>/hid` (пример —
`tests/hardware/esp32s3/hid`) используется `tools/host/hid_smoke.py` на
Windows HID API (`ctypes`/`hid.dll`). Прошивка `1209:0004` — vendor-defined
HID с 8-байтными Input/Output/Feature отчётами без Report ID: OUT-отчёт
эхом возвращается в IN, Feature-отчёт хранится в устройстве и доступен
через `SET_REPORT`/`GET_REPORT`.

Скрипт находит HID-коллекцию по VID/PID, проверяет feature
`HidD_SetFeature`/`HidD_GetFeature`, затем два output-отчёта через
`WriteFile` (interrupt OUT) и их эхо через `ReadFile` (interrupt IN).
Проверено на ESP32-S3: 0 ошибок. Важно: HID-дескриптор и report descriptor
запрашиваются **standard** interface-запросом `GET_DESCRIPTOR` (`0x81`), а не
class-запросом; это учтено в `nyausb::hid`.

## 5. Особенности платформ

### ESP32-S3 (DWC2) — реализовано

Исходники: `port/soc/esp32s3/nyausb_backend_esp32s3.[ch]`, заголовок
`nyausb_backend_esp32s3.h`. Примеры прошивок:
`tests/hardware/esp32s3/conformance` (vendor conformance) и
`tests/hardware/esp32s3/cdc_acm` (CDC-эхо).

Реализация:

- PHY и часы — через `usb_new_phy()` (OTG, internal PHY, device mode),
  управление подключением — только `DCTL.SDIS` (`hw_connect` не задаётся).
  **Не переопределять** `USB_WRAP.otg_conf` (pad pulls) после
  `usb_new_phy()`: на ESP32-S3 это вызывало периодические щелчки в
  аудиотракте (I2S/STA339BWS);
- DWC2 работает в **slave mode без DMA**: регистры через bitfields
  `USB_DWC`, данные — через FIFO (`USB0.fifo[...]`);
- раскладка FIFO по фактическому `GHWCFG3.dfifodepth = 200` слов:
  RX 80 слов, EP0 16 слов, IN1..IN4 по 16 слов; для ISO IN размер TX FIFO
  динамически увеличивается под `max_packet` (например, 48 слов для
  192-байтного пакета), `GDFIFOCFG = 200`;
- до 4 IN + 4 OUT эндпоинтов помимо EP0; поддерживаются bulk, interrupt и
  ISO (full-speed, один пакет на фрейм);
- non-control IN — не более одного пакета (`len <= max_packet`); флаг
  `NYAUSB_XFER_ZLP` реализован отдельной zero-length фазой;
- OUT — до 1023 пакетов, multi-packet;
- EP0: после `SETUP_DONE` OUT-направление переводится в NAK-состояние
  (`ep0_out_dormant()`), чтобы DWC2 не принял data stage раньше, чем задача
  разберёт SETUP; SETUP перевзводится после завершения control-трансфера
  (status IN/OUT) или через stall-состояние с `SUPCNT=3`;
- `set_address_prepare()` записывает `DCFG.devaddr` до status IN;
- события из ISR складываются в кольцевую очередь (64 записи, `portMUX`);
- прерывание — `ETS_USB_INTR_SOURCE` через `esp_intr_alloc`.

Ограничения: только Full Speed; нет remote wakeup; IN ≤ одного пакета;
вместо DMA — копирование через FIFO; `nyausb_backend_esp32s3_get_debug()`
даёт снимок счётчиков/регистров для диагностики.

ISO в DWC2 (общий код для ESP32-S3 и STM32F4): в `DIEPTSIZ` для ISO IN
выставляется `MC=1`, данные пишутся в TX FIFO после `EPENA`, для ISO IN/OUT
при перевзводе выставляется чётность следующего фрейма (`SETEVENFR` /
`SETODDFR`), обрабатывается NAK/underrun ISO IN. Прошивка Audio на
ESP32-S3: `tests/hardware/esp32s3/audio` (`1209:0008`, playback stereo 48 кГц
через I2S/STA339BWS + capture mono 48 кГц ADC1_CH8).

Проверено на железе (ESP32-S3, PlatformIO + ESP-IDF 5.5.0):

- Windows перечисляет CDC-устройство `1209:0001` через `usbser.sys`;
  эхо 13/64/100/300 байт проходит;
- conformance-устройство `1209:0002` с драйвером WinUSB/libusb проходит
  `tools/host/conformance_usb.py` полностью: 9/9 сценариев (PING/GET_INFO,
  control payload, READ_PATTERN, loopback, backpressure, DISCARD_RX,
  halt/clear OUT и IN, периодический interrupt IN по SOF);
- на Windows после STALL для снятия halt нужно использовать
  `libusb_clear_halt`/`dev.clear_halt(ep)` (а не только ручной
  `CLEAR_FEATURE`), иначе хост-пайп остаётся остановленным; скрипт это
  учитывает;
- 64-байтовое эхо завершается ZLP; хост-скрипт явно потребляет ZLP после
  таких передач и корректно пропускает zero-length чтения при сливе очереди.

Сборка/прошивка: PlatformIO (`pio run -e esp32s3 -t upload` в каталоге
проекта; UART-порт платы CH343 — COM45, скорость 115200).

Примечание: после выделения общего DWC2-ядра ESP32-S3-файл
`nyausb_backend_esp32s3.c` содержит только SoC-обвязку (PHY, pull-up,
IRQ, критические секции); логика контроллера находится в
`port/controller/dwc2/nyausb_dwc2.c`.

### ESP32-S2 (DWC2) — реализовано и проверено на LOLIN S2 Mini

Исходники: `port/soc/esp32s2/nyausb_backend_esp32s2.[ch]` (общий
`port/controller/dwc2/nyausb_dwc2.c`). Используется `usb_new_phy()` с
internal PHY в device mode, прерывание `ETS_USB_INTR_SOURCE`, критические
секции на `portMUX`; в `hw_init()` размер FIFO уточняется по
`USB_DWC.ghwcfg3_reg.dfifodepth` (с консервативным запасом 200 слов).
Conformance-проект: `tests/hardware/esp32s2/conformance` (`lolin_s2_mini`).
Сборка PlatformIO/ESP-IDF 5.5.0: RAM 12560 Б, flash 197406 Б. Прошивка
и проверка:

```sh
pio run -d tests/hardware/esp32s2/conformance -e esp32s2 -t upload
python tools/host/conformance_usb.py --vid 0x1209 --pid 0x0002
```

Проверено на LOLIN S2 Mini: устройство `1209:0002` / `ESP32S2-CONF`
(Windows WinUSB), `conformance_usb.py` — 9/9 сценариев, 0 ошибок
(ping/info, control payload, read_pattern, loopback, backpressure,
discard_rx, halt/clear OUT/IN, periodic interrupt). Вошло через 1200 bps
touch / auto-reset PlatformIO.

Дополнительно проверен CDC-ACM (`tests/hardware/esp32s2/cdc_acm`, `1209:0001`,
serial `ESP32S2-CDC`, RAM 11816 Б, flash 198034 Б): Windows создаёт COM-порт
(COM90), `tools/host/cdc_echo.py --vid 0x1209 --pid 0x0001` проходит эхо
13/64/100/300 байт — `4 size(s), 0 failure(s)`.

**ESP32-C3 и ESP32-C6:** `SOC_USB_OTG_SUPPORTED` отсутствует; доступен только
фиксированный USB-Serial/JTAG контроллер, поэтому бэкенд nyausb для этих
чипов невозможен.

### STM32F4 (DWC2) — реализовано для OTG FS (STM32F411)

Общий контроллерный код: `port/controller/dwc2/nyausb_dwc2.[ch]`. SoC-обвязка:
`port/soc/stm32f4/nyausb_backend_stm32f4.[ch]`, тестовая прошивка —
`tests/hardware/stm32f4/conformance`.

- Общий DWC2-слой не зависит от вендорских заголовков: регистры и битовые
  поля описаны в `nyausb_dwc2.c`. SoC-порт передаёт базу регистров, размеры
  FIFO, TRDT, признак `GDFIFOCFG`, хуки PHY/подключения и критические секции.
  ESP32-S3 и STM32F4 используют один и тот же код DWC2.
- STM32F4-обвязка использует CMSIS (`stm32f4xx.h`): GPIOA/OTG FS clock,
  PA11/PA12 AF10, `GCCFG` (PWRDWN, NOVBUSSENS, без VBUS sensing), NVIC
  `OTG_FS_IRQn`; `OTG_FS_IRQHandler` вызывает `nyausb_dwc2_isr()`.
- STM32F411, HCLK 96 МГц (HSE 25 МГц, SYSCLK 96 МГц, USB 48 МГц):
  `fifo_total_words=320`, `rx=80`, `tx=16` (всего 160 слов), `trdt=6`,
  `has_gdfifocfg=0`.
- Критические секции — сохранение/восстановление PRIMASK. Приложение настраивает
  PLL/часы до `nyausb_init()`. При использовании HAL нужно определить
  `SysTick_Handler` с `HAL_IncTick()`: иначе weak-обработчик из startup
  зацикливается после первого тика и main не доходит до USB-событий.
- Сборка: CMake + `arm-none-eabi-gcc`, `STM32F4_CUBE_DIR` указывает на проект
  с HAL/CMSIS (проверено на `stm32f411-usb-audio`).
- Проверено на STM32F411CEU6: conformance-устройство `1209:0002`
  (`STM32F4-CONF`) проходит `tools/host/conformance_usb.py` 9/9;
  CDC-прошивка `tests/hardware/stm32f4/cdc_acm` (`1209:0001`)
  проходит `tools/host/cdc_echo.py` (13/64/100/300 байт).
- Audio-прошивка `tests/hardware/stm32f4/audio` (`1209:0009`): UAC1
  playback stereo 48 кГц (I2S2 → PCM5102A, PLLI2S 384/25/5 → 48 кГц) и
  capture stereo 48 кГц (I2S1 → INMP441); DMA1 Stream4 (TX) и DMA2 Stream0
  (RX), двойная буферизация по 1 мс; громкость — программное затухание
  0…80 дБ с шагом 3 дБ (слайдер UAC −127…+127 дБ сжимается в этот диапазон).
  Для сборки нужен `stm32f4xx_hal_i2s_ex.c`
  (иначе `HAL_I2S_Init` ссылается на `HAL_I2SEx_FullDuplex_IRQHandler`).

### STM32F1 (USB FS device, PMA + BTABLE) — реализовано (STM32F103C8/CB)

Контроллерный слой: `port/controller/stm32_usb_fs/nyausb_stm32_usb_fs.[ch]`.
SoC-обвязка: `port/soc/stm32f1/nyausb_backend_stm32f1.[ch]`.
Прошивки: `tests/hardware/stm32f1/conformance` и `tests/hardware/stm32f1/cdc_acm`.

- Контроллер работает с raw-регистрами USB FS (без CMSIS/SPL): 8 endpoint-
  регистров (EP0..EP7), 512-байтная PMA и таблица дескрипторов BTABLE в
  начале PMA. EP0 — control 64 байта; EP1..EP7 — bulk/interrupt, по одному
  направлению на номер, один буфер на направление. PMA-аллокатор: таблица
  `0x00..0x3F`, EP0 RX `0x40`, EP0 TX `0x80`, остальные буферы с `0xC0`.
- PMA: 16-битные слова с шагом 4 байта; поля BTABLE (`ADDR_TX/COUNT_TX/
  ADDR_RX/COUNT_RX`) — через 2, запись 32-битная. `COUNT_RX` кодируется
  через `BL_SIZE/NUM_BLOCK` (для 64 байт — 32-байтные блоки).
- EPnR: STAT_TX/STAT_RX и DTOG — toggle-поля (запись 1 переключает),
  CTR_RX/CTR_TX снимаются записью 0. ISR снимает CTR-флаги, переводит
  направление в NAK и выставляет pending-флаги; копирование PMA и разбор
  EP0 (SETUP/OUT/IN/status) выполняются в task-контексте через
  `poll_event()`. Ядро из ISR не вызывается.
- IN: один пакет + опциональный ZLP, как в DWC2; OUT: multi-packet,
  после завершения пакета RXSTAT остаётся NAK до следующего `ep_read`
  (backpressure). halt/clear сбрасывает DTOG; `SET_ADDRESS` пишет
  `DADDR = addr | EF` после status stage.
- SoC-обвязка использует CMSIS `stm32f10x.h`: включает GPIOA/USB clock,
  выбирает USB clock `PLL/1.5` (72 МГц → 48 МГц), настраивает PA11/PA12
  (AF push-pull, 10 МГц), разрешает `USB_LP_CAN1_RX0_IRQn` и
  `USB_HP_CAN1_TX_IRQn`; оба вектора вызывают `nyausb_stm32_usb_fs_isr()`.
  Критические секции — сохранение/восстановление PRIMASK.
- Сборка: CMake + `arm-none-eabi-gcc`, `STM32F1_CUBE_DIR` указывает на
  каталог с `CMSIS/ST/STM32F10x` (проверено на
  `smart_archive_controller/main/source/core103/source`). Для GCC нужен
  `cmsis_gcc.h`; CMake ищет его в
  `${STM32F1_CUBE_DIR}/../../base/source/FreeRTOS/CMSIS_RTOS` или берёт
  `STM32F1_CMSIS_COMPAT_DIR`. `SystemInit()` из CMSIS настраивает 72 МГц
  от HSE 8 МГц; PA11/PA12 и USB включаются бэкендом.
- Прошивка: `st-flash --reset write ...bin 0x08000000`; при отсутствии NRST
  сброс через `openocd -f interface/stlink.cfg -f target/stm32f1x.cfg -c
  "init; reset run; exit"`. На Blue Pill pull-up на D+ аппаратный: после
  смены прошивки Windows сохраняет старое устройство, пока USB-кабель
  физически не переподключён (программный импульс disconnect на PA12 в
  `hw_connect()` на этой плате кэш хоста не сбрасывает).
- Проверено на STM32F103C8/CB: conformance-устройство `1209:0002`
  (`STM32F1-CONF`) проходит `tools/host/conformance_usb.py` 9/9;
  CDC-прошивка `tests/hardware/stm32f1/cdc_acm` (`1209:0001`,
  `STM32F1-CDC`) проходит `tools/host/cdc_echo.py` 4/4 (13/64/100/300 байт).

### STM32WB55 (USB FS device, PMA 1024 Б) — реализовано

Контроллерный слой: общий `port/controller/stm32_usb_fs/nyausb_stm32_usb_fs.[ch]`
(режим `pma_access = 1`). SoC-обвязка:
`port/soc/stm32wb55/nyausb_backend_stm32wb55.[ch]`. Прошивки:
`tests/hardware/stm32wb55/conformance` и `tests/hardware/stm32wb55/cdc_acm`.

- Контроллер FSDEV с базой `0x40006800` и PMA `0x40006C00`: **1024 байта**,
  байтовая адресация (`PMA_ACCESS = 1` в ST HAL). BTABLE — 8 байт на
  endpoint (поля `ADDR_TX/COUNT_TX/ADDR_RX/COUNT_RX` — 16-битные, упакованы
  подряд, таблица `0x00..0x3F`), PMA и регистры USB доступны 16-битными
  обращениями. В общем слое это задаётся `port.pma_access = 1`; для STM32F1
  остаётся `pma_access = 2` (адрес в единицах 2 байт, 16-битные слова с шагом
  4 байта, 32-битные обращения к регистрам, PMA 512 Б).
- SoC-обвязка не зависит от внешнего кварца: HSI48 (`RCC_CRRCR.HSI48ON/RDY`)
  и CRS с синхронизацией от USB SOF (`CLK48SEL = HSI48`, `RELOAD = 47999`,
  `FELIM = 0x22`); `PWR->CR2.USV` (VDDUSB); `GPIOA` clock, PA11/PA12 — AF10
  push-pull very high speed; подключение через `USB_BCDR.DPPU`; NVIC
  `USB_LP_IRQn`/`USB_HP_IRQn` вызывают `nyausb_stm32_usb_fs_isr()`.
  Критические секции — сохранение/восстановление PRIMASK.
- Тестовые прошивки переводят SYSCLK на HSI16 (`RCC->CR` HSION → `CFGR` SW=HSI)
  и используют линкер-скрипт `STM32WB55_FLASH.ld` (flash 512K, RAM — SRAM1
  192K, стек на `0x20030000`). На проверенной Black Pill **SRAM2**
  (`0x20030000–0x2003FFFF`) не отвечает (bus fault) — вершина стека на
  `0x20040000` приводила к HardFault в `__libc_init_array`.
- Сборка: CMake + `arm-none-eabi-gcc`; `STM32WB_CUBE_DIR` указывает на
  `cmsis_device_wb` (`Include/`, `Source/Templates/gcc/startup_stm32wb55xx_cm4.s`,
  `Source/Templates/system_stm32wbxx.c`, `CMSIS/Include/core_cm4.h`) или на
  корень `STM32CubeWB`. Прошивка: `st-flash write <bin> 0x08000000`; без NRST
  сброс через `openocd -f interface/stlink.cfg -f target/stm32wbx.cfg -c
  "init; reset run; exit"`.
- Проверено на STM32WB55 Black Pill: conformance-устройство `1209:0002`
  (`STM32WB55-CONF`) проходит `tools/host/conformance_usb.py` 9/9;
  CDC-прошивка `tests/hardware/stm32wb55/cdc_acm` (`1209:0001`,
  `STM32WB55-CDC`) проходит `tools/host/cdc_echo.py` 4/4 (13/64/100/300 байт).
- Для `conformance_usb.py` на Windows потребовались `pyusb`, x64-битная
  `libusb-1.0.dll` и драйвер WinUSB (libwdi) для vendor-интерфейса; для
  `cdc_echo.py` — `pyserial` (пакет `serial` 0.0.97 на это место не годится).

### AVR (ATmega32U4) — реализовано (Arduino Pro Micro 16 МГц)

Контроллерный слой: `port/controller/avr_usb/nyausb_avr_usb.[ch]`.
SoC-обвязка: `port/soc/atmega32u4/nyausb_backend_atmega32u4.[ch]`.
Прошивки: `tests/hardware/avr/conformance` и `tests/hardware/avr/cdc_acm`
(CMake + `avr-gcc`, без Arduino core — его `USBCore.cpp` определяет свои
`USB_GEN_vect`/`USB_COM_vect` и конфликтует с бэкендом).

- 8-битный MCU, 16-битные указатели/`size_t`; RAM 2.5 КБ, поэтому лимиты ядра
  уменьшены через compile definitions: `MAX_FUNCTIONS=1`, `MAX_ENDPOINTS=4/3`,
  `MAX_INTERFACES=2/1`, `CONFIG_DESC_MAX=128/64`, CDC-буферы по 64.
  CDC-прошивка занимает ~1.1 КБ RAM (1060 bss + 66 data), conformance —
  ~1.9 КБ (1867 bss + 78 data) из-за буферов самого тестового девайса.
- Строки и прочие константы во flash передаются через `nyausb_rom_progmem()`
  (добавлен в `rom.[ch]` под `__AVR__`, читает через `pgm_read_byte`).
- AVR USB: 6 эндпоинтов помимо EP0, каждый только IN или только OUT,
  single-bank; EP0 — control 64. Конфигурация эндпоинтов при добавлении/
  удалении пересобирает выделение памяти в порядке номеров (как в LUFA).
- FIFO обслуживается в task-контексте (`poll_event`): ISR только читает SETUP
  (`USB_COM_vect`) и общие события (`USB_GEN_vect`: reset, SOF, suspend,
  wakeup) и кладёт их в компактную очередь; ядро из ISR не вызывается.
- IN: один пакет (<= max_packet) + опциональный ZLP, как в DWC2. OUT:
  поддерживается multi-packet до `ep_read` буфера; после завершения OUT-пакета
  банк остаётся занятым (`RXOUTI` не сбрасывается) до следующего
  `nyausb_ep_read`, что даёт корректный NAK (backpressure) на AVR.
- CLOCK: HSE 16 МГц (Pro Micro) → PLL 48 МГц (`PINDIV`, `PLLE`, `PLOCK`),
  `UHWCON.UVREGE`, `USBCON.USBE/FRZCLK/OTGPADE`; attach/detach через
  `UDCON.DETACH`. Критические секции — сохранение/восстановление `SREG`.
- Прошивка через штатный Caterina/Arduino Micro USB-загрузчик (отдельный
  ISP/отладчик не нужен): `tests/hardware/avr/upload.py` делает 1200 bps touch
  CDC-прошивки (или vendor-запрос `0x0A` conformance-прошивке, если задан
  `bootloader_hook`), находит порт загрузчика `VID_2341&PID_0037` и запускает
  `avrdude -c avr109 -p atmega32u4`. Загрузчик живёт ~8 секунд после сброса;
  если окно истекло, нужен физический RST/переподключение.
- Проверено на Arduino Pro Micro (ATmega32U4, 16 МГц): CDC-эхо
  13/64/100/300 байт (`tools/host/cdc_echo.py`) — 4/4; conformance-устройство
  `1209:0002` (`ATMEGA32U4-CONF`) проходит `tools/host/conformance_usb.py`
  9/9, включая backpressure, halt/clear OUT/IN и периодический interrupt IN
  по SOF. Переход в загрузчик по 1200 bps touch проверен на CDC-прошивке,
  через vendor-запрос `0x0A` — на conformance-прошивке.
- ISO на AVR не поддерживается (как и в остальных текущих бэкендах).

### AT32F403A (AT32F403ACGU7, USB FS device) — реализовано

Контроллерный слой: общий `port/controller/stm32_usb_fs/nyausb_stm32_usb_fs.[ch]`
в режиме `pma_access = 2` (регистрово совместим с STM32F1 FSDEV: 32-битные
регистры с шагом 4, PMA 512 Б по адресу `base + 0x400 = 0x40006000`, адреса
буферов в 2-байтовых единицах, half-word с шагом 4, BTABLE — 8 байт на
endpoint). SoC-обвязка: `port/soc/at32f403a/nyausb_backend_at32f403a.[ch]`.
Прошивки: `tests/hardware/at32f403a/{conformance,cdc_acm}`.

- Тактирование USB не зависит от внешнего кварца: внутренний HICK в режиме
  48 МГц (`CRM->misc1.hickdiv = 1`, `misc3.hick_to_sclk = 1`,
  `misc3.hick_to_usb = 1`) с подстройкой ACC (`ACC->c1/c2/c3 =
  7980/8000/8020`, `ctrl1.entrim/calon`). Включены часы GPIOA/IOMUX/ACC/USB.
- PA11/PA12 настраиваются как MUX push-pull с усиленным драйвером
  (`GPIOA->cfghr`, nibble `0x9`); USB FS на AT32F403A использует их без
  remap. Подключение: `USB->cfg.puo = 0` (полярность инверсная: 0 = pull-up
  включён) и `USB->ctrl.disusb = 0`; отключение — `puo = 1`, `disusb = 1`.
  Прерывания: `USBFS_L_CAN1_RX0_IRQn = 20` / `USBFS_H_CAN1_TX_IRQn = 19`,
  векторы `USBFS_L_CAN1_RX0_IRQHandler` / `USBFS_H_CAN1_TX_IRQHandler`.
- Сборка: CMake + `arm-none-eabi-gcc`; `AT32_CUBE_DIR` указывает на корень
  `AT32F403A_407_Firmware_Library` (нужны `libraries/cmsis/cm4` и
  `libraries/drivers/inc`; драйверы Artery `.c` не компилируются). В
  `tests/hardware/at32f403a/inc/` лежит минимальный `at32f403a_407_conf.h`
  (`HICK_VALUE`/`HEXT_VALUE`, подключение заголовков периферии). Линкер —
  `AT32F403AxC_FLASH.ld` из SDK (256K flash / 96K RAM).
- Прошивка: встроенный USB DFU AT32. Вход — удержание BOOT0/KEY при
  сбросе/подаче питания; устройство определяется как `2e3c:df11` («AT32
  Bootloader DFU»). На Windows один раз нужен WinUSB-драйвер (Zadig). Заливка:
  `dfu-util -d 2e3c:df11 -a 0 -s 0x08000000:leave -D <bin>` (alt 0 —
  Internal Flash; alt 1 — Option Byte, его не трогать). После `:leave`
  устройство перечисляется как `1209:0002` / `1209:0001`.
- Проверено на AT32F403ACGU7 Black Pill: conformance-устройство `1209:0002`
  (`AT32F403A-CONF`) проходит `tools/host/conformance_usb.py` 9/9;
  CDC-прошивка `tests/hardware/at32f403a/cdc_acm` (`1209:0001`,
  `AT32F403A-CDC`) проходит `tools/host/cdc_echo.py` 4/4 (13/64/100/300 байт).
- Для `conformance_usb.py` на Windows нужна x64-битная `libusb-1.0.dll`;
  для DFU-устройства `2e3c:df11` — WinUSB через Zadig.

### K1986BE92FI / MDR1211FI (Milandr MDR USB device) — реализовано

Контроллерный слой: `port/controller/milandr_usb/nyausb_milandr_usb.[ch]`
(собственный, не использует `USB_Library` Milandr). SoC-обвязка:
`port/soc/k1986be92fi/nyausb_backend_k1986be92fi.[ch]`.
Прошивки: `tests/hardware/k1986be92fi/{conformance,cdc_acm}`.

- Контроллер `MDR_USB` (`0x40010000`): SEP0 — control EP0, SEP1..SEP3 —
  три non-control endpoint (по одному направлению на номер), пакет до 64 Б,
  FIFO на каждый SEP (`RXFD/RXFDC_L/RXFDC_H/RXFC/TXFD/TXFC`). ISO не
  поддерживается. Регистры `CTRL`, `HSCR`, `SC`, `SIM` пишутся через
  set/clear-маски (`USB_SFR_SET`: младшие 16 бит — set, старшие — clear);
  `SIS` очищается записью единиц.
- ISR (`nyausb_milandr_usb_isr`) только запоминает `SCRESETEV`/`SCSOFREC` и
  сканирует `EPRDY` вооружённых SEP: `SCTDONE` — общий флаг, поэтому
  `scan_done()` вызывается и в ISR, и в `pump()` (task-контекст), чтобы
  потерянное ребро `SCTDONE` не теряло завершение. Разбор SETUP/EP0/FIFO
  идёт в `poll_event`/`pump` в критической секции (PRIMASK).
- EP0: вооружение под SETUP (`EPEN | EPSSTALL_NotReply`, `EPDATASEQ=Data0`,
  `EPRDY`), чтение 8 байт SETUP из FIFO, IN/OUT data stage и status stage
  с явным `ep0_data1` (стартует с Data1 после SETUP, чередуется после каждого
  пакета, включая ZLP), STALL с повторным вооружением по следующему
  SETUP/транзакции. `SA` обновляется в `op_set_address` после status stage.
- Non-control: IN — программный data toggle (`EPDATASEQ` пишется перед
  каждым пакетом; `len <= max_packet`, ZLP-фаза по флагу `NYAUSB_XFER_ZLP`),
  OUT — data toggle ведёт аппаратура, прошивка только перевзводит `EPRDY`
  (как в SPL `USB_EP_doDataOut`), multi-packet OUT завершается по короткому
  пакету или заполнению буфера. Halt: `EPSSTALL_Reply | EPRDY_Ready`,
  повторный STALL на каждую новую транзакцию до `CLEAR_FEATURE(HALT)`.
- Тактирование (SoC-обвязка): `PER_CLOCK` бит 2 (USB PCLK); HSE 8 МГц ON и
  ожидание `HSE_RDY`; `USB_CLOCK` — `USB_CLK_EN | C2_SEL | C1 = HSEdiv1`;
  `PLL_CONTROL` — `PLL_USB_ON | MUL = 6 (0x5)`; ожидание `PLL_USB_RDY`;
  NVIC `USB_IRQn = 2`, вектор `USB_IRQHandler`. CPU остаётся на HSI 8 МГц.
  `HSCR` в `op_init`: сброс ядра (`RESET_CORE_Reset` → задержка →
  `RESET_CORE_Work`), device mode, pull-up/reset TX/RX; в `set_connected(true)`:
  `EN_RX | EN_TX | DP_PULLUP`; `SC = SCGEN | SCFSP_Full | SCFSR_12Mb`.
- Сборка: CMake + `arm-none-eabi-gcc` (cortex-m3, soft float);
  `MDR32_CUBE_DIR` указывает на `common` примеров
  `K1986BE92FI-Mini_usb_examples` (`Drivers/CMSIS/CoreSupport`,
  `Drivers/CMSIS/DeviceSupport/{inc,startup}`, `Drivers/SPL/{inc}`,
  `Drivers/SPL` с `MDR32FxQI_config.h`, startup
  `Startup/startup_gcc_MDR32F9Q2I.s`, `system_K1986VE9xI.c`). SPL-драйверы
  `.c` и `USB_Library` не компилируются. Линкер `MDR32F9Q2I.ld` — 128K
  flash / 32K RAM (`0x08000000`/`0x20000000`).
- Прошивка: OpenOCD `target/mdr32f9q2i.cfg` (flash-драйвер `mdr`),
  интерфейс `interface/cmsis-dap.cfg` (`transport select swd`) или
  `interface/stlink.cfg`:
  `program <bin> 0x08000000 verify reset exit`. После перепрошивки на Windows
  драйвер может не стартовать на первом перечислении — помогает
  `openocd ... -c "init" -c "reset run" -c exit` или переподключение USB.
- Проверено на K1986BE92FI-Mini (CMSIS-DAP ESP32-S3): conformance-прошивка
  `1209:0002` (`K1986BE92FI-CONF`) проходит `tools/host/conformance_usb.py`
  9/9; CDC-прошивка `1209:0001` (`K1986BE92FI-CDC`) проходит
  `tools/host/cdc_echo.py` 4/4 (13/64/100/300 байт). Для `conformance_usb.py`
  на Windows нужна x64 `libusb-1.0.dll` и WinUSB-драйвер для `1209:0002`.

### WCH32V307 (WCH USBFS device) — реализовано

Контроллерный слой: `port/controller/wch_usbfs/nyausb_wch_usbfs.[ch]`.
SoC-обвязка: `port/soc/wch32v307/nyausb_backend_wch32v307.[ch]`.
Прошивки: `tests/hardware/wch32v307/conformance` и
`tests/hardware/wch32v307/cdc_acm`.

- Контроллер работает с raw-регистрами WCH USBFSD (`BASE_CTRL`, `UDEV_CTRL`,
  `INT_EN`, `DEV_ADDR`, `INTER_FG/INT_ST`, `RX_LEN`, `UEPx_y_MOD`,
  `UEPn_DMA`, `UEPn_TX_LEN/TX_CTRL/RX_CTRL`). В отличие от STM32F1, здесь нет
  PMA/BTABLE: буферы эндпоинтов находятся в системной SRAM, их адреса
  записываются в `UEPn_DMA`; применены статические буферы `ep0_buf[64]` и
  `ep_buf[7][64]` с выравниванием 4.
- EP0 — control 64 байта (общий буфер для SETUP/OUT/IN), EP1..EP7 —
  bulk/interrupt, по одному направлению на номер. Ответы и data toggle
  (`T_TOG/R_TOG`) ведутся вручную: IN-пакет — `TX_LEN` + `TX_CTRL = ACK` с
  текущим toggle, в ISR ответ переводится в NAK, в task-pump toggle
  инвертируется; OUT — `RX_CTRL = ACK`, в ISR NAK, копирование в
  task-pump, при завершении NAK остаётся (backpressure), до следующего
  `ep_read`. ZLP и halt/clear (сброс toggle) поддержаны.
- ISR (`USBFS_IRQHandler`) только разбирает `INT_FG/INT_ST`, снимает флаги
  и выставляет события/флаги (`SETUP`, `IN`, `OUT`, `SOF`, `BUS_RST`,
  `SUSPEND/RESUME`); ядро из ISR не вызывается. EP0 стадии и копирование
  буферов выполняются в `poll_event()` в task-контексте. SOF включается
  через `UIE_DEV_SOF`, события `UIS_TOKEN_SOF` дают `NYAUSB_EVENT_SOF`
  (номер кадра недоступен, передаётся 0).
- SoC-обвязка использует WCH SDK (`ch32v30x.h`, SPL `RCC`): для CH32V307
  (D8C) настраивает 48 МГц USB от USBPHY PLL (`RCC_USBCLK48MConfig(USBPHY)`,
  `RCC_USBHSPLLCLKConfig(HSE)`, `RCC_USBHSConfig(Div2)`,
  `RCC_USBHSPLLCKREFCLKConfig(4M)`, `RCC_USBHSPHYPLLALIVEcmd`), включает
  `USBFS`/`USBHS` clock и `USBFS_IRQn`. Критические секции — только
  `__disable_irq()/__enable_irq()` (WCH CSR 0x800): обращение к `mstatus`
  (`__get_MSTATUS`) на QingKe V4 вызывает illegal-instruction trap —
  проверено на железе.
- Сборка: CMake 3.24+ и `riscv-wch-elf-gcc` 12.2.0 из MounRiver Studio 3
  (`WCH_TOOLCHAIN_DIR`), SDK распаковывается из `CH32V307VCT.zip`
  (`WCH32_SDK_ZIP`/`WCH32_SDK_DIR`), используются `Startup/startup_ch32v30x_D8C.S`,
  `User/system_ch32v30x.c`, `Core/core_riscv.c`, `Peripheral/src/ch32v30x_rcc.c`,
  `Ld/Link.ld`, флаги `-march=rv32imac -mabi=ilp32 -mno-save-restore`.
- Прошивка: MounRiver OpenOCD (`bin/wch-riscv.cfg`, WCH-LinkE в режиме RV):
  `openocd -f wch-riscv.cfg -c "init" -c "halt" -c "program <elf> verify reset exit"`
  (ELF-путь с прямыми слэшами). Для USB-проверки нужен кабель к разъёму
  USBFS самой платы CH32V307; WCH-Link — отдельный USB-интерфейс (SWD/RV
  + UART COM). Бэкенд управляет подключением программно (`UC_DEV_PU_EN`),
  поэтому после перепрошивки устройство перечисляется заново без
  переподключения.
- Проверено на CH32V307VCT6: conformance-устройство `1209:0002`
  (`WCH32V307-CONF`) проходит `tools/host/conformance_usb.py` 9/9;
  CDC-прошивка `tests/hardware/wch32v307/cdc_acm` (`1209:0001`,
  `WCH32V307-CDC`) проходит `tools/host/cdc_echo.py` 4/4
  (13/64/100/300 байт).

## 6. Критерий готовности бэкенда

1. Проект собирается для целевой платформы.
2. Устройство с `nyausb::conformance_device` перечисляется на реальном ПК.
3. `tools/host/conformance_usb.py` проходит все поддерживаемые сценарии
   (для контроллеров без SOF/irq-эндпоинтов — с явно отмеченными
   исключениями).
4. Smoke-прошивка с `nyausb::cdc_acm` работает со штатным драйвером ОС.
5. Ядро и функции не изменялись ради интеграции.
