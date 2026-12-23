# USBasp / TPI

Функция `nyausb::usbasp` реализует протокол программатора USBasp (fischl.de,
improved firmware nerdralph) вместе с расширением TPI для tinyAVR
(ATtiny4/5/9/10/20/40). Исходник: `src/functions/usbasp/usbasp.c`, публичный
API — `include/nyausb/usbasp.h`.

Функция переносимая: использует только API ядра, не зависит от контроллера и
не выделяет память динамически. Низкоуровневый доступ к пинам (ISP SPI/RESET/
SCK и TPI single-wire) предоставляет приложение через колбэки.

## Интерфейс и VID/PID

| Элемент | Значение |
|---|---|
| Interface | 1 интерфейс, vendor-specific class `0xFF`, subclass/protocol `0x00` |
| Endpoints | нет (только control EP0) |
| Запросы | vendor, recipient DEVICE: `0x40` OUT / `0xC0` IN, `bRequest` = функция USBasp |
| Родной VID:PID | `16C0:05DC` (shared V-USB PID) |
| Строки | manufacturer `www.fischl.de`, product `USBasp` (avrdude проверяет обе строки) |
| WCID | MS OS 1.0: OS string `0xEE`, vendor code `0x5D`, compatible ID `WINUSB` |

С родными VID/PID и строками устройство подхватывает штатный `avrdude -c usbasp`
без Zadig на Windows (WinUSB ставится автоматически по WCID). В тестовой
прошивке `tests/hardware/esp32s3/usbasp` используются именно эти значения.

## API

```c
typedef struct nyausb_usbasp_callbacks {
    void (*isp_enable)(void *user, bool enabled);
    void (*isp_set_reset)(void *user, bool asserted);
    void (*isp_set_sck)(void *user, uint8_t option);
    uint8_t (*isp_transfer)(void *user, uint8_t out);
    void (*tpi_connect)(void *user, uint16_t delay);
    void (*tpi_disconnect)(void *user);
    void (*tpi_send)(void *user, uint8_t byte);
    uint8_t (*tpi_recv)(void *user);
    void (*delay_ms)(void *user, uint16_t ms);
} nyausb_usbasp_callbacks_t;

typedef struct nyausb_usbasp_config {
    nyausb_rom_t interface_string; /* optional */
    uint32_t capabilities;         /* по умолчанию NYAUSB_USBASP_CAP_TPI */
    uint32_t poll_limit;           /* 0 = 100000 */
} nyausb_usbasp_config_t;
```

- `isp_enable` — `true`: SCK/MOSI/RESET на выход, MISO input с pull-up;
  `false`: пины в high-Z, pull-up снят;
- `isp_set_reset` — active-low RESET: `true` = низкий уровень (сброс);
- `isp_set_sck` — опция SCK `1..13` (`NYAUSB_USBASP_SCK_500`..`SCK_3000K`);
  `AUTO (0)` функция разрешает в `1500K` и при неудаче снижает опцию;
- `isp_transfer` — SPI mode 0, MSB-first, один байт;
- `tpi_connect(delay)` — настройка TPICLK/TPIDATA (open-drain + pull-up) и
  RESET, активация TPI и 32 такта с высоким уровнем данных;
- `tpi_disconnect` — импульс RESET и перевод пинов в high-Z;
- `tpi_send` / `tpi_recv` — кадр TPI: start (0), 8 бит LSB-first, чётный
  parity, 2 stop-бита (1); `tpi_recv` возвращает 0 при таймауте/ошибке
  чётности;
- `delay_ms` — миллисекундная задержка (используется для ISP).

## Протокол

Все запросы — vendor control transfers на EP0. Значения `wValue`/`wIndex`
несут четыре байта `cmd[0..3]` как в `avrdude`:
`wValue = cmd[0] | (cmd[1] << 8)`, `wIndex = cmd[2] | (cmd[3] << 8)`,
`wLength` — размер data stage. `CONNECT`, `TRANSMIT`, `ENABLEPROG`,
`SETLONGADDRESS`, `SETISPSCK`, `TPI_*`, `GETCAPABILITIES` отправляются как IN
(`0xC0`) с ожидаемым ответом (возможно нулевой длины); `WRITEFLASH`,
`WRITEEEPROM`, `TPI_WRITEBLOCK` — как OUT (`0x40`) с data stage.

| bRequest | Функция | Назначение |
|---|---|---|
| `0x01` | `CONNECT` | применить SCK, включить ISP-пины, импульс RESET, `hiaddr=0xFF` |
| `0x02` | `DISCONNECT` | освободить пины, `sck=AUTO` |
| `0x03` | `TRANSMIT` | 4 байта raw ISP (из wValue/wIndex), ответ 4 байта |
| `0x04` | `READFLASH` | чтение flash: адрес из wValue (или SETLONGADDRESS), длина wLength (≤256) |
| `0x05` | `ENABLEPROG` | вход в ISP-режим: `AC 53 00 00`, ACK `0x53` на 3-м байте; ответ `0`/`1` |
| `0x06` | `WRITEFLASH` | запись flash: wValue — адрес, wIndex — `page_size` и `blockflags`; data stage — байты |
| `0x07` | `READEEPROM` | чтение EEPROM |
| `0x08` | `WRITEEEPROM` | запись EEPROM (пауза 10 мс на байт) |
| `0x09` | `SETLONGADDRESS` | 32-битный адрес `wValue | (wIndex << 16)`, новый режим адресации |
| `0x0A` | `SETISPSCK` | сохранить опцию SCK (0..13); ответ 1 байт `0` |
| `0x0B` | `TPI_CONNECT` | `wValue` — задержка TPI; `tpi_connect(delay)` |
| `0x0C` | `TPI_DISCONNECT` | `SSTCS(TPISR)=0`, затем `tpi_disconnect()` |
| `0x0D` | `TPI_RAWREAD` | 1 байт ответа = `tpi_recv()` |
| `0x0E` | `TPI_RAWWRITE` | `tpi_send(wValue & 0xFF)` |
| `0x0F` | `TPI_READBLOCK` | адрес wValue, длина wLength; `SSTPR0/1` + `SLD_INC` на байт |
| `0x10` | `TPI_WRITEBLOCK` | адрес wValue, data stage; `SOUT(NVMCMD)=WORD_WRITE`, `SST_INC` + `NVMCSR` busy-опрос на байт |
| `0x7F` | `GETCAPABILITIES` | 4 байта little-endian, бит 0 — TPI (`0x01`) |

### ISP

- `CONNECT` вызывает `isp_set_sck` (`AUTO → 1.5 МГц`), `isp_enable(true)`,
  импульс RESET (1 мс) и оставляет RESET в низком уровне.
- `ENABLEPROG` для каждой опции SCK (начиная с 1.5 МГц для AUTO) делает до
  3 попыток: `RESET` высокий (1 мс) → низкий (20 мс) → `AC 53 00 00`;
  успех — `0x53` во втором ответном байте (3-й SPI-байт). При неудаче опция
  уменьшается на 1 до `500 Гц`.
- `READFLASH`/`WRITEFLASH` используют байтовые адреса (слово = адрес >> 1),
  low/high байт выбирается битом 3 команды (`0x20/0x28`, `0x40/0x48`).
  При переходе через 64 КиБ отправляется `LOAD EXTENDED ADDRESS`
  (`4D 00 <address >> 17> 00`).
- `WRITEFLASH`: `page_size` извлекается из `wIndex` (`low = page_size & 0xFF`,
  `high nibble = page_size >> 8`, младший ниббл — `blockflags`: `FIRST=1`,
  `LAST=2`). При `page_size != 0` байты загружаются в page buffer, при
  заполнении страницы или по `LAST` выполняется `WRITE PAGE` (`0x4C`) и
  пауза 5 мс. При `page_size == 0` каждый байт пишется сразу (commit после
  старшего байта слова).
- Максимальный размер data stage — 256 байт (avrdude использует блоки 200 Б);
  при превышении запрос отклоняется (STALL).

### TPI

- `TPI_CONNECT` передаёт `wValue` в `tpi_connect`; бит-бэнг и кадрирование
  (start/8 LSB/parity/2 stop) реализуются платформой.
- `TPI_READBLOCK` выставляет PR через `SSTPR(0)/SSTPR(1)`, затем для каждого
  байта шлёт `SLD_INC` и читает ответ.
- `TPI_WRITEBLOCK` выставляет PR, затем для каждого байта: `SOUT(NVMCMD)`,
  `NVMCMD_WORD_WRITE`, `SST_INC`, байт; после каждого байта опрашивает
  `NVMCSR` до снятия `BSY` (не более `poll_limit` итераций).
- `TPI_RAWWRITE`/`TPI_RAWREAD` дают хосту прямые байты TPI (avrdude сам
  выполняет `SKEY` и настройку `TPIPCR`).

### Ограничения

- Нет PDI/XPROG и JTAG: XMEGA (PDI) через USBasp не программируется — для
  XMEGA нужен AVRISP mkII XPROG/PDI или отдельная реализация PDI.
- Нет isochronous и non-control эндпоинтов (USBasp использует только EP0).
- Скорость ISP/TPI определяется платформенными колбэками; на ESP32-S3
  bit-bang ограничен ~200 кГц по SPI (авто-снижение SCK в `ENABLEPROG`
  учитывает это автоматически).

## Host-тесты

`tests/host/test_usbasp.c`, цель `nyausb.usbasp` (5 сценариев):

- дескрипторы (vendor interface `0xFF`, 0 эндпоинтов) и WCID OS descriptors;
- ISP basic: `GETCAPABILITIES`, `SETISPSCK`, `CONNECT`, `TRANSMIT`,
  `ENABLEPROG` с авто-снижением SCK, `DISCONNECT`, deconfigure;
- ISP memory: legacy-адрес и `SETLONGADDRESS`, 200-байтное multi-packet
  чтение, paged/word запись с `FIRST/LAST`, EEPROM, `LOAD EXTENDED ADDRESS`;
- TPI: `TPI_CONNECT`, `RAWWRITE`/`RAWREAD`, `READBLOCK`, `WRITEBLOCK` с
  busy-опросом `NVMCSR`, `TPI_DISCONNECT`;
- ошибки/маршрутизация: превышение 256 Б → STALL, нулевая запись, неизвестные
  запросы, interface-recipient vendor → STALL.

## Аппаратная проверка

Прошивка: `tests/hardware/esp32s3/usbasp` (PlatformIO/ESP-IDF; ESP32-S3
DevKitC-1, CH343 UART для прошивки, нативный USB для USBasp):

| Сигнал | GPIO ESP32-S3 | Arduino Nano |
|---|---|---|
| SCK / TPICLK | GPIO4 | D13 |
| MOSI / TPIDATA | GPIO5 | D11 (для TPI — open-drain + pull-up) |
| MISO | GPIO6 | D12 (для 5 В цели — делитель 1к/2к) |
| RESET | GPIO7 | RESET |

Проверено на Windows (WinUSB через WCID, x64 `libusb-1.0.dll`):
`16C0:05DC`, строки `www.fischl.de` / `USBasp` / `ESP32S3-USBASP`,
`bDeviceClass=0xFF`, интерфейс `0xFF` с 0 эндпоинтов; `python
tools/host/usbasp_smoke.py --vid 0x16C0 --pid 0x05DC` — все проверки PASS
(`USBASP TEST PASS`) **без подключённого AVR-таргета**: capabilities=`0x01`
(TPI), `CONNECT`/`DISCONNECT`, `TRANSMIT` (ответ `FF FF FF FF`), чтение
flash/EEPROM (`FF`), OUT-стадии `WRITEFLASH`/`WRITEEEPROM`, `ENABLEPROG`
возвращает `1` (цель не отвечает) после авто-снижения SCK, TPI-запросы
(`CONNECT`/`RAWWRITE`/`RAWREAD`→`00`/`READBLOCK`→нули/`WRITEBLOCK`/`DISCONNECT`).
Проверка с реальной целью (ATmega/ATtiny) — следующий шаг; XMEGA требует PDI.
