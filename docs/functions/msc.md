# MSC

Функция `nyausb::msc` реализует USB Mass Storage Class (Bulk-Only Transport)
на одном интерфейсе с bulk IN/OUT. Исходник: `src/functions/msc/msc.c`,
публичный API — `include/nyausb/msc.h`.

Функция переносимая: использует только API ядра и не зависит от контроллера
или платформы. Блочное устройство предоставляет приложение через колбэки;
функция не содержит 512-байтного промежуточного буфера и разбивает
bulk-пакеты (до 64 байт) на запросы чтения/записи диапазонов внутри
логического блока.

## Интерфейс и эндпоинты

| Элемент | Значение |
|---|---|
| Interface | class `0x08` (Mass Storage), subclass `0x06` (SCSI transparent), protocol `0x50` (Bulk-Only Transport) |
| Bulk OUT | 64 байта (CBW и данные исходящих команд) |
| Bulk IN | 64 байта (данные и CSW) |

CBW — 31 байт, CSW — 13 байт. Поддерживаются `GET_MAX_LUN` (`0xFE`) и
`BULK_ONLY_MASS_STORAGE_RESET` (`0xFF`).

## Конфигурация

```c
typedef struct nyausb_msc_callbacks {
    bool (*ready)(void *user);
    bool (*read)(void *user, uint32_t lba, uint16_t offset, void *buf,
                 uint16_t len);
    bool (*write)(void *user, uint32_t lba, uint16_t offset,
                  const void *buf, uint16_t len);
    void (*flush)(void *user);
} nyausb_msc_callbacks_t;

typedef struct nyausb_msc_config {
    uint32_t block_count; /* число логических блоков, >= 1 */
    uint16_t block_size;  /* байт в блоке, 1..4096 */
    nyausb_rom_t vendor;   /* INQUIRY, до 8 символов */
    nyausb_rom_t product;  /* INQUIRY, до 16 символов */
    nyausb_rom_t revision; /* INQUIRY, до 4 символов */
    nyausb_rom_t interface_string; /* необязательная строка интерфейса */
} nyausb_msc_config_t;
```

`callbacks.read` обязателен. Если `callbacks.write == NULL`, носитель
только для чтения: `WRITE(10)` завершается ошибкой с sense `DATA PROTECT`.
`ready` и `flush` необязательны. Строки INQUIRY дополняются
пробелами/обрезаются до указанной длины. Геометрия и строки передаются в
`config`, callback-и провайдера — в `callbacks`; обе структуры копируются в
объект при `nyausb_msc_init()`.

Инициализация:

```c
static nyausb_msc_t msc;
...
nyausb_msc_callbacks_t cb;

memset(&mc, 0, sizeof(mc));
mc.block_count = 16;
mc.block_size = 512;
mc.vendor = rom_str("nyausb");
mc.product = rom_str("RAMDisk 16x512");
mc.revision = rom_str("1.0");
memset(&cb, 0, sizeof(cb));
cb.read = disk_read;
cb.write = disk_write;
nyausb_msc_init(&msc, NULL, &mc, &cb);
nyausb_function_t *functions[] = { &msc.function };
nyausb_init(&dev, backend, &cfg, functions, 1);
```

## API

| Функция | Назначение |
|---|---|
| `nyausb_msc_init(msc, user, config, callbacks)` | Инициализация функции до `nyausb_init()`; `config` и `callbacks` копируются |
| `nyausb_msc_is_configured(msc)` | true между `configured(true)` и `configured(false)`/reset |

## Протокол и SCSI

Функция обслуживает BOT-состояния CBW → Data (IN/OUT) → CSW, проверяет
подпись/CBW-теги, разбивает данные на 64-байтные пакеты, обрабатывает
короткие передачи/ZLP и остаток (`residue`), при ошибках вычитывает
bulk OUT до конца команды. SCSI-подмножество: `TEST UNIT READY`,
`REQUEST SENSE`, `INQUIRY`, `READ CAPACITY(10)`, `READ FORMAT CAPACITIES`,
`READ(10)`, `WRITE(10)`, `MODE SENSE(6/10)`, `START STOP UNIT`,
`PREVENT/ALLOW`, `VERIFY(10)`, `SYNCHRONIZE CACHE(10)`, `REPORT LUNS`.
Неподдерживаемые команды завершаются `CHECK CONDITION` с `INVALID COMMAND`.

## Проверка

- Host-тесты: `tests/host/test_msc.c`, CTest-имя `nyausb.msc` (4 сценария:
  дескрипторы и class-запросы, INQUIRY/READ CAPACITY/MODE SENSE, READ/WRITE,
  write-protect и некорректные CBW).
- Hardware smoke:
  - `tests/hardware/wch32v307/msc` (`1209:0005`, product `nyausb MSC`,
    serial `WCH32V307-MSC`) — BOT/MSC с RAM-диском `s_disk[16][512]`
    (16 логических блоков по 512 байт), начальный детерминированный паттерн
    `(lba * 37 + i) & 0xFF`, INQUIRY `nyausb`/`RAMDisk 16x512`/`1.0`, строка
    интерфейса `MSC`. Сборка: text 16408, data 0, bss 12224;
  - `tests/hardware/esp32s3/msc` (`1209:0005`, product `nyausb MSC`, serial
    `ESP32S3-MSC`) — тот же RAM-диск/SCSI на PlatformIO + ESP-IDF (DWC2);
    сборка: RAM 23648 Б, flash 231081 Б;
  - `tests/hardware/stm32f4/msc` (`1209:0005`, product `nyausb MSC`, serial
    `STM32F4-MSC`) — тот же RAM-диск/SCSI на CMake + STM32F4 HAL (DWC2,
    OTG FS); сборка: text 20696, data 28, bss 35520. В главном цикле
    используется `HAL_Delay(1)`: без него первый `READ(10)` на 512 байт
    после перечисления отдаёт только первый 64-байтный пакет и зависает до
    USB reset (после reset повторное чтение проходит). Попытка перенести
    запись TX FIFO до `EPENA` в общем DWC2-бэкенде сломала IN-обмен и была
    отменена;
  - `tests/hardware/stm32f1/msc` (`1209:0005`, product `nyausb MSC`, serial
    `STM32F1-MSC`) — тот же RAM-диск/SCSI на CMake + STM32F1 CMSIS (USB FS
    device, PMA/BTABLE); сборка: text 17212, data 16, bss 13116. Плотный
    цикл `nyausb_task()` работает без задержки;
  - `tests/hardware/avr/msc` (`1209:0005`, product `nyausb MSC`, serial
    `ATmega32U4-MSC`) — тот же RAM-диск/SCSI на CMake + AVR CMSIS (AVR USB,
    single-bank); сборка: text 19934, data 68, bss 1241 → 1309 Б RAM. Для
    экономии SRAM 16×512 диск отдаёт детерминированный паттерн для
    незаписанных секторов и хранит в RAM кэш только одного последнего
    записанного сектора (512 Б). Linux пишет на блочное устройство целую
    4-КиБ страницу (8 секторов), поэтому запись в сектор 2 затирает кэш
    последним сектором 7; проверка записи/чтения выполняется для последних
    секторов страниц 15 и 7 (по одному).

Проверено на Raspberry Pi (Raspberry Pi OS, kernel 6.18, aarch64) для всех
пяти плат (CH32V307, ESP32-S3, STM32F4, STM32F1, ATmega32U4): Linux
`usb-storage` создаёт `/dev/sda`; `lsblk` показывает
`sda 8K nyausb RAMDisk 16x512 usb`; dmesg — `16 512-byte logical blocks`.
Начальный паттерн совпал в секторах 0/1/7/15; запись паттерна
`(0x5A + i * 7) & 0xFF` в сектора 2 и 15 (для AVR — последовательно в 15 и
7 из-за однократного кэша и 4-КиБ страниц) с `O_SYNC` + `fsync` +
`blockdev --flushbufs` и последующее чтение также совпали — `MSC TEST PASS`.
На Windows ESP32-S3-вариант также перечисляется как
`USBSTOR\DISK&VEN_NYAUSB&PROD_RAMDISK_16X512&REV_1.0\ESP32S3-MSC&0`
(`Win32_DiskDrive`: 8192 байт); прямой доступ к `\\.\PhysicalDriveN`
без прав администратора недоступен, поэтому data path проверялся на Linux.
