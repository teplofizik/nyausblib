# AVRISP mkII

Функция `nyausb::avrisp` реализует программатор AVRISP mkII с V2-протоколом
поверх bulk-эндпоинтов. Исходник: `src/functions/avrisp/avrisp.c`, публичный
API — `include/nyausb/avrisp.h`.

Функция переносимая: использует только API ядра, не зависит от контроллера и
платформы и не выполняет динамического выделения памяти. Низкоуровневый доступ
к SPI, RESET, SCK и задержкам предоставляет приложение через колбэки.

## Интерфейс и эндпоинты

| Элемент | Значение |
|---|---|
| Interface | class `0xFF` (vendor-specific), subclass/protocol `0x00` |
| Bulk OUT | 64 байта (команды V2 от хоста) |
| Bulk IN | 64 байта (ответы V2 хосту) |

Для устройства обычно задают `device_class = 0xFF`, `device_subclass = 0`,
`device_protocol = 0` в `nyausb_device_config_t`.

Родной VID:PID прототипа AVRISP mkII: **`03EB:2104`** (Atmel; строки
`ATMEL` / `AVRISP mkII`). С ним устройство подхватывают штатные avrdude
(`-c avrisp2`, `-c avrispmkII`) и Atmel Studio. В тестовых прошивках
`tests/hardware/*/avrisp` используется `1209:0007` (pid.codes), а для
`tools/host/avrisp_probe.py`/`avrisp_smoke.py` VID/PID задаются аргументами.

## Конфигурация

```c
typedef struct nyausb_avrisp_callbacks {
    uint8_t (*transfer)(void *user, uint8_t out);
    void (*set_reset)(void *user, bool asserted, uint8_t polarity);
    void (*set_sck)(void *user, uint8_t sck_duration);
    void (*enable)(void *user, bool enabled);
    void (*delay_ms)(void *user, uint16_t ms);
} nyausb_avrisp_callbacks_t;
```

- `transfer` — полно-дуплексный обмен одним байтом SPI (возвращает MISO);
- `set_reset(user, asserted, polarity)` — управление RESET таргета.
  `asserted = true` означает удержание таргета в сбросе; `polarity` — значение
  параметра `PARAM_RESET_POLARITY` от хоста (`1` — активный низкий уровень,
  `0` — активный высокий). При `asserted = false` линию нужно отпустить
  (по возможности перевести в high-Z/вход);
- `set_sck` — необязательный; применяет `PARAM_SCK_DURATION` перед входом в
  режим программирования;
- `enable` — необязательный; включается/выключается после входа/выхода из
  режима программирования;
- `delay_ms` — необязательный; используется для задержек ISP.

```c
typedef struct nyausb_avrisp_config {
    nyausb_rom_t interface_string;
    uint8_t build_number_low;
    uint8_t build_number_high;
    uint8_t hw_version;
    uint8_t sw_major;
    uint8_t sw_minor;
    uint8_t vtarget;          /* 0.1 В, например 50 = 5.0 В */
    uint8_t sck_duration;     /* индекс SCK из V2-протокола */
    uint8_t reset_polarity;   /* 1 = активный низкий RESET */
    uint8_t discharge_delay;
    uint32_t poll_limit;      /* 0 = NYAUSB_AVRISP_DEFAULT_POLL_LIMIT */
} nyausb_avrisp_config_t;
```

`nyausb_avrisp_config_defaults(&cfg)` заполняет значения по умолчанию
(SW 1.0, VTARGET 3.3 В, SCK index 6, RESET active-low, `poll_limit = 100000`).
Callback-и ISP задаются отдельной структурой `nyausb_avrisp_callbacks_t` и
передаются в `nyausb_avrisp_init()` вместе с конфигурацией; колбэки получают
`user` из `init()`.

## Инициализация

```c
static nyausb_avrisp_t avrisp;
static nyausb_device_t dev;

static void app_init(void)
{
    nyausb_avrisp_config_t cfg;
    nyausb_avrisp_callbacks_t cb;

    nyausb_avrisp_config_defaults(&cfg);
    memset(&cb, 0, sizeof(cb));
    cb.transfer = board_spi_xfer;
    cb.set_reset = board_set_reset;
    cb.set_sck = board_set_sck;
    cb.enable = board_spi_enable;
    cb.delay_ms = board_delay_ms;
    cfg.vtarget = 50;
    nyausb_avrisp_init(&avrisp, &board, &cfg, &cb);

    nyausb_function_t *fns[] = { &avrisp.function };
    nyausb_init(&dev, backend, &device_cfg, fns, 1);
}
```

Периодически вызывайте `nyausb_task(&dev)`; `nyausb_avrisp_is_configured()`
показывает, активен ли интерфейс.

## Транспорт и пакетирование

- Хост присылает V2-команды bulk OUT-пакетами по 64 байта. Длинные команды
  (`PROGRAM_FLASH_ISP`, `PROGRAM_EEPROM_ISP` — до 266 байт, `SPI_MULTI` — до
  259 байт) собираются в буфер 280 байт; конец команды определяется по длине
  из заголовка.
- Если длина команды кратна 64, хост может завершить передачу ZLP: функция
  принимает и отбрасывает ZLP после обработки команды. ZLP не обязателен —
  следующий ненулевой пакет трактуется как новая команда.
- Ответы формируются целиком в буфере 280 байт и отправляются пакетами по
  64 байта. Если длина ответа кратна 64, после последнего пакета отправляется
  терминальный ZLP.
- Неизвестные команды и команды с некорректной длиной: функция вычитывает
  bulk-передачу до короткого пакета/ZLP и возвращает `STATUS_CMD_UNKNOWN` или
  `STATUS_CMD_FAILED`.

## Поддерживаемые команды V2

| Команда | Код | Примечание |
|---|---|---|
| `CMD_SIGN_ON` | `0x01` | возвращает `AVRISP_MK2` |
| `CMD_SET_PARAMETER` | `0x02` | запись `SCK_DURATION`, `RESET_POLARITY`, `DISCHARGEDELAY` |
| `CMD_GET_PARAMETER` | `0x03` | чтение параметров, включая версии, VTARGET, статус |
| `CMD_LOAD_ADDRESS` | `0x06` | big-endian 32-bit адрес; бит 31 взводит загрузку extended address |
| `CMD_RESET_PROTECTION` | `0x0A` | подтверждение OK |
| `CMD_ENTER_PROGMODE_ISP` | `0x10` | синхронизация, `set_sck`, assertion RESET, `enable(true)` |
| `CMD_LEAVE_PROGMODE_ISP` | `0x11` | снятие RESET, `enable(false)`, задержки |
| `CMD_CHIP_ERASE_ISP` | `0x12` | 4 байта команды; задержка или опрос busy |
| `CMD_PROGRAM_FLASH_ISP` | `0x13` | word/page режимы, commit page, polling/задержка |
| `CMD_READ_FLASH_ISP` | `0x14` | до 256 байт, переключение low/high byte |
| `CMD_PROGRAM_EEPROM_ISP` | `0x15` | побайтовая запись |
| `CMD_READ_EEPROM_ISP` | `0x16` | до 256 байт |
| `CMD_PROGRAM_FUSE_ISP` / `CMD_PROGRAM_LOCK_ISP` | `0x17` / `0x19` | 4 байта SPI |
| `CMD_READ_FUSE_ISP` / `LOCK` / `SIGNATURE` / `OSCCAL` | `0x18` / `0x1A` / `0x1B` / `0x1C` | выбор байта ответа `RetByte` (1..4) |
| `CMD_SPI_MULTI` | `0x1D` | произвольный SPI-обмен `TxBytes`/`RxBytes`/`RxStartAddr` |

### Flash и extended address

Адрес в `LOAD_ADDRESS` и внутренний счётчик `address` — byte-адрес в
терминах протокола AVRISP mkII: при программировании/чтении flash он
увеличивается на 1 после пары байт (low/high), для EEPROM — после каждого
байта. При переходе счётчика через границу 64 КБ (младшие 16 бит стали
нулевыми) перед следующей операцией отправляется `LOAD EXTENDED ADDRESS`
(`0x4D 0x00 <address>>16 0x00`). Бит 31 в `LOAD_ADDRESS` также взводит этот
флаг.

### Таймауты

Операции `ready/busy`, `value` polling и проверка завершения программирования
ограничены `poll_limit` итерациями (по умолчанию 100000, переопределяется в
конфигурации). При исчерпании возвращается `STATUS_RDY_BSY_TOUT` (`0x81`) или
`STATUS_CMD_TOUT` (`0x80`). Это исключает зависание USB-задачи при
неотвечающем таргете.

## Host-тесты

`tests/host/test_avrisp.c`, цель `nyausb.avrisp`:

- дескрипторы и перечисление;
- `SIGN_ON`, параметры, `LOAD_ADDRESS`, `RESET_PROTECTION`,
  `READ_SIGNATURE_ISP` (`1E 95 0F`), `READ_FUSE_ISP` (low/high/ext
  `FF/DA/FD`), `READ_LOCK_ISP` (`FF`), `READ_OSCCAL_ISP` (`80`),
  `SPI_MULTI`, неизвестные команды и drain полного 64-байтного пакета;
  специализированные `READ_*_ISP` возвращают байт данных из выбранного
  `RetByte` (1..4), неверный `RetByte` → `ST_ILLEGAL_PARAM` (`CA`);
- `ENTER/LEAVE_PROGMODE_ISP`, программирование и чтение flash/EEPROM,
  256-байтный ответ (несколько IN-пакетов), ответ ровно 64 байта с ZLP,
  OUT-команды 64+ZLP и 64+6;
- chip erase с busy polling, таймаут polling, fixed delay, fuse/lock,
  загрузка extended address через границу 64 КБ и по биту 31.

## Аппаратная проверка

Hardware smoke:

- `tests/hardware/wch32v307/avrisp` (`1209:0007`, product `nyausb AVRISP`,
  serial `WCH32V307-AVRISP`, интерфейс vendor-specific `0xFF`, bulk OUT/IN
  по 64 байта): сборка text 16804, data 0, bss 6760;
- `tests/hardware/esp32s3/avrisp` (`1209:0007`, product `nyausb AVRISP`,
  serial `ESP32S3-AVRISP`): тот же V2-эмулятор на PlatformIO + ESP-IDF
  (DWC2), bulk OUT `0x01` / IN `0x81`; сборка: RAM 18184 Б, flash 231873 Б;
- `tests/hardware/stm32f4/avrisp` (`1209:0007`, product `nyausb AVRISP`,
  serial `STM32F4-AVRISP`): тот же V2-эмулятор на CMake + STM32F4 HAL
  (DWC2, OTG FS), bulk OUT `0x01` / IN `0x81`; сборка: text 21376, data 28,
  bss 30056;
- `tests/hardware/stm32f1/avrisp` (`1209:0007`, product `nyausb AVRISP`,
  serial `STM32F1-AVRISP`): тот же V2-эмулятор на CMake + STM32F1 CMSIS
  (USB FS device, PMA/BTABLE), bulk OUT `0x01` / IN `0x82`; сборка: text
  17896, data 16, bss 7652;
- `tests/hardware/avr/avrisp` (`1209:0007`, product `nyausb AVRISP`, serial
  `ATmega32U4-AVRISP`): тот же V2-эмулятор на CMake + AVR CMSIS (AVR USB,
  single-bank), bulk OUT `0x01` / IN `0x82`; сборка: text 19532, data 108,
  bss 1236 → 1344 Б RAM. Из-за 2.5 КБ RAM эмулятор компактный: flash 64 Б,
  EEPROM 8 Б, чтение вне 64 Б возвращает `0xFF` (тест AVR использует адрес 0
  вместо 0x100/0x200).

Прошивка не требует реального AVR-чипа: колбэки ISP подключены к встроенному
эмулятору `isp_sim_t` (на CH32V307/ESP32-S3/STM32F4/STM32F1 — flash 2048 Б,
EEPROM 256 Б; на ATmega32U4 — flash 64 Б, EEPROM 8 Б). Эмулятор моделирует
классические AVR ISP-команды: `READ SIGNATURE` `30 00 <addr> 00` (`1E 95 0F`),
`READ FUSE` low/high/ext `50 00`/`58 08`/`50 08` → `FF/DA/FD`, `READ LOCK`
`58 00` → `FF`, `READ CALIBRATION` `38 00 00 00` → `80`, `CHIP ERASE`
`AC 80 00 00` (flash/EEPROM → `0xFF`), page commit (`0x4C`), busy polling и
`LOAD EXTENDED ADDRESS`; на `AC 53 00 00` (Enter Programming Mode) возвращает
`0x53` на 3-м SPI-байте.
Параметры: build 4/5, hw 3, sw 1.2, vtarget 50, sck 6, reset polarity 1,
discharge delay 7, poll limit 8.

Проверено на Raspberry Pi (Raspberry Pi OS, kernel 6.18, aarch64) для всех
пяти плат (CH32V307, ESP32-S3, STM32F4, STM32F1, ATmega32U4) через `pyusb`
(запуск с `sudo` и `PYTHONPATH` на user-site). Перед тестом выполняется
`dev.reset()`; `pyusb` находит bulk OUT `0x01`, bulk IN `0x82` (CH32V307,
STM32F1, ATmega32U4) или `0x81` (ESP32-S3, STM32F4). Пройдены:

- `CMD_SIGN_ON` → `01 00 0A "AVRISP_MK2"`;
- `GET_PARAMETER`: vtarget `32` (50), build low/high `04`/`05`, hw version
  `03`, sw major/minor `01`/`02`, reset polarity `01`, sck `06`;
  `SET/GET_PARAMETER sck` (`03`/`06` переключаются); неизвестный параметр и
  запись read-only vtarget → `ST_CMD_FAILED` (`C0`); неизвестная 1-байтная
  команда → `ST_CMD_UNKNOWN` (`C9`);
- `RESET_PROTECTION`, `LOAD_ADDRESS`, `ENTER_PROGMODE_ISP`,
  `LEAVE_PROGMODE_ISP`;
- `PROGRAM_FLASH_ISP`/`READ_FLASH_ISP` 8 Б, `PROGRAM_EEPROM_ISP`/
  `READ_EEPROM_ISP` 3 Б, `READ_SIGNATURE_ISP` (`1E`, `95`, `0F`),
  `READ_OSCCAL_ISP`, `SPI_MULTI`, `READ_FUSE_ISP` с неверным `RetByte` →
  `ST_ILLEGAL_PARAM` (`CA`);
- чтение 256 Б — ответ 259 Б, собранный из нескольких bulk-пакетов;
  чтение 61 Б — ответ ровно 64 Б + терминальный ZLP, после чего следующий
  `SIGN_ON` подтверждает сохранение синхронизации;
- запись 54 Б (команда ровно 64 Б) и 60 Б (команда 70 Б, OUT-пакеты 64+6) с
  обратным чтением;
- `CHIP_ERASE_ISP` с busy polling и fixed delay, `PROGRAM_FUSE_ISP`,
  `PROGRAM_LOCK_ISP`, `READ_FUSE_ISP`;
- неизвестная команда ровно 64 Б: ответ `77 C9` приходит только после ZLP
  (`pyusb` сам ZLP не отправляет, нужен явный zero-length `write`);
- финальный `SIGN_ON` — `AVRISP TEST PASS`.

Тот же набор проверок вынесен в `tools/host/avrisp_smoke.py`:

```sh
python tools/host/avrisp_smoke.py --vid 0x1209 --pid 0x0007
```

На Windows (ESP32-S3, `ESP32S3-AVRISP`, `1209:0007`) скрипт пройден через
`pyusb`/WinUSB (драйвер WinUSB для `1209:0007` ставится Zadig, нужна x64
`libusb-1.0.dll`): `SIGN_ON`, параметры, `SET/GET_PARAMETER`, signature
`1E 95 0F`, программирование/чтение flash и EEPROM, `SPI_MULTI`, chip erase,
256-байтное чтение, 61-байтный ответ с ZLP и full-size команда с ZLP — все
проверки PASS, итог `AVRISP TEST PASS`. Это проверка USB/V2-протокола со
встроенным эмулятором AVR-таргета.

### Реальный AVR-таргет (ESP32-S3 GPIO ISP)

`tests/hardware/esp32s3/avrisp_hw` — та же функция `nyausb::avrisp`, но
ISP-колбэки подключены к реальным пинам ESP32-S3 (bit-bang SPI mode 0 +
RESET): `SCK=GPIO4`, `MOSI=GPIO5`, `MISO=GPIO6`, `RESET=GPIO7`; частота SCK
берётся из таблицы `SCK_DURATION` (Атмеловская таблица частот), но bit-bang
ограничен ~200 кГц. Сборка/прошивка — PlatformIO (ESP-IDF, как `avrisp`):

```sh
pio run -d tests/hardware/esp32s3/avrisp_hw -e esp32s3
pio run -d tests/hardware/esp32s3/avrisp_hw -e esp32s3 -t upload
python tools/host/avrisp_probe.py --vid 0x1209 --pid 0x0007
```

Подключение к Arduino Nano (ATmega328P, 5 В): `GPIO4→D13 (SCK)`,
`GPIO5→D11 (MOSI)`, `GPIO6←D12 (MISO)` через делитель 1 кОм / 2 кОм
(5 В → 3.3 В), `GPIO7→RESET`, общий GND; питание Nano — 5 В с ESP32-S3.
Проверено на Arduino Nano: `SIGN_ON`, `ENTER_PROGMODE_ISP` (синхронизация
`AC 53 00 00`), signature `1E 95 0F` (команда `30 00 <addr> 00`), fuse
low/high/ext `FF/DA/FD`, lock `FF`; полное чтение flash 32 КБ (бэкап
`nano_flash_backup.bin`), `CHIP_ERASE_ISP` (`AC 80 00 00`), страничное
программирование (128-байтные страницы, `PROG_MODE=0x91`, commit page),
verify тестового паттерна и восстановление исходных 32 КБ с побайтовой
проверкой — всё PASS. Для реального таргета приложению нужно реализовать `transfer`
поверх аппаратного или программного SPI и корректно управлять RESET/SCK; на STM32/
ESP32/WCH это обычно GPIO + SPI, на AVR — USART в SPI-режиме или bit-bang.


## XPROG / PDI (XMEGA)

Для XMEGA через XPROG-команды V2 (`CMD_XPROG`, `CMD_XPROG_SETMODE`) в
`nyausb_avrisp_callbacks_t` есть опциональные callbacks:
`pdi_connect`, `pdi_disconnect`, `pdi_send`, `pdi_recv` и пара
`pdi_lock`/`pdi_unlock` для защиты многофреймовой PDI-операции.

Реализация в `src/functions/avrisp/avrisp.c` повторяет последовательности
Atmel-ICE:

- инициализация: `STCS CTRL=0xC6`, `LDCS CTRL`, `STCS STATUS=0xFD`,
  `LDCS STATUS`, `STCS RESET=0x59`, `KEY` (8 байт), `LDCS STATUS` до бита
  `NVMEN` (`0x02`);
- PDI-кадр: start, 8 бит LSB, чётная parity, 2 stop-бита;
- `REPEAT` кодируется как `0xA1 lo hi` (2-байтный счётчик);
- перед чтением памяти выполняется `NVM.CMD=0`, `NVM.DATA0=0xFF` и
  чтение обоих регистров обратно;
- сигнатура (`0x01000090`) читается напрямую `ST ptr direct (0x6B)` +
  `LD *ptr++ (0x24)`;
- fuses/lock (`0x008F0020..0x008F0027`) — через `NVM.CMD=READ_FUSES (0x07)`;
- flash/EEPROM (`< 0x01000000`) — через `NVM.CMD=READ_NVM (0x43)`;
- запись/стирание страниц идут через `NVM.CMD` + `CTRLA.CMDEX`.

Эталонные значения ATxmega128A4U (проверено Atmel-ICE и ESP32-S3):
signature `1E 97 46`, fuses `FF 00 FF FF FE F7`, lock `FF`.

На ESP32-S3 (`tests/hardware/esp32s3/avrisp_hw`) PDI тактируется
bit-bang и требует непрерывного `PDI_CLK` (иначе цель отключает PDI через
~100 мкс). Keep-alive выдаётся между USB-событиями в `usb_task`; idle-задача
ядра 0 снята с Task WDT, чтобы предупреждение WDT в UART не прерывало PDI
через 5 с.
