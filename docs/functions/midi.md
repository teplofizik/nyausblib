# USB MIDI

Функция `nyausb::midi` реализует USB MIDI 1.0 (MIDI Streaming) на одном
интерфейсе с bulk IN/OUT. Исходник: `src/functions/midi/midi.c`, публичный
API — `include/nyausb/midi.h`.

Функция переносимая: использует только API ядра и не зависит от контроллера
или платформы. Обмен идёт 4-байтными USB-MIDI event packets в bulk-пакетах
до 64 байт; приложение само формирует/разбирает MIDI-события.

## Интерфейс и эндпоинты

| Элемент | Значение |
|---|---|
| Interface | class `0x01` (Audio), subclass `0x03` (MIDI Streaming), protocol `0x00` |
| Bulk OUT | 64 байта (MIDI IN jack, хост → устройство) |
| Bulk IN | 64 байта (MIDI OUT jack, устройство → хост) |

Дескрипторы включают MS header, embedded MIDI IN/OUT jacks и CS endpoint
descriptors. Функция занимает один интерфейс.

## Конфигурация и API

```c
typedef struct nyausb_midi_config {
    nyausb_rom_t interface_string; /* необязательная строка интерфейса */
} nyausb_midi_config_t;

typedef struct nyausb_midi_callbacks {
    void (*in_done)(nyausb_midi_t *midi, void *user, nyausb_status_t status,
                    uint16_t transferred);
    void (*out_ready)(nyausb_midi_t *midi, void *user, const uint8_t *data,
                      uint16_t len);
} nyausb_midi_callbacks_t;

void nyausb_midi_init(nyausb_midi_t *midi, void *user,
                      const nyausb_midi_config_t *config,
                      const nyausb_midi_callbacks_t *callbacks);
nyausb_status_t nyausb_midi_write(nyausb_midi_t *midi, const void *data,
                                  uint16_t len);
bool nyausb_midi_is_configured(const nyausb_midi_t *midi);
bool nyausb_midi_in_busy(const nyausb_midi_t *midi);
```

- `out_ready` вызывается для каждого принятого bulk OUT пакета; данные
  валидны только во время вызова;
- `nyausb_midi_write()` копирует до 64 байт (непустая кратность 4) во
  внутренний буфер и отправляет как один bulk IN пакет; при занятом
  предыдущем пакете возвращает `NYAUSB_ERR_BUSY`, вне конфигурации —
  `NYAUSB_ERR_STATE`, при неверной длине/указателе — `NYAUSB_ERR_INVALID`;
- `in_done` уведомляет о завершении IN-транзакции.

Пример инициализации:

```c
static nyausb_midi_t midi;
nyausb_midi_callbacks_t cb;

memset(&mc, 0, sizeof(mc));
mc.interface_string = rom_str("MIDI");
memset(&cb, 0, sizeof(cb));
cb.in_done = cb_in_done;
cb.out_ready = cb_out_ready;
nyausb_midi_init(&midi, NULL, &mc, &cb);
nyausb_function_t *functions[] = { &midi.function };
nyausb_init(&dev, backend, &cfg, functions, 1);
```

## Ограничения

- Одновременно в полёте один bulk IN пакет (до 64 байт).
- Один интерфейс с одной парой embedded IN/OUT jack.
- Нет встроенного парсинга/генерации MIDI-сообщений и буферизации потока:
  маршрутизацию и разбор 4-байтных USB-MIDI event packets выполняет
  приложение через `out_ready`/`nyausb_midi_write()`.

## Проверка

- Host-тесты: `tests/host/test_midi.c`, CTest-имя `nyausb.midi` (2 сценария:
  дескрипторы/перечисление и IN/OUT-обмен).
- Hardware smoke:
  - `tests/hardware/wch32v307/midi` (`1209:0006`, product `nyausb MIDI`,
    serial `WCH32V307-MIDI`) — эхо: принятый bulk OUT пакет (до 64 байт,
    кратный 4) копируется в pending-буфер и отправляется обратно через
    `nyausb_midi_write()`; при занятом IN пакет ждёт. Сборка: text 13652,
    data 0, bss 4016;
  - `tests/hardware/esp32s3/midi` (`1209:0006`, product `nyausb MIDI`,
    serial `ESP32S3-MIDI`) — тот же loopback на PlatformIO + ESP-IDF (DWC2).
    Сборка: RAM 15440 Б, flash 228149 Б;
  - `tests/hardware/stm32f4/midi` (`1209:0006`, product `nyausb MIDI`,
    serial `STM32F4-MIDI`) — тот же loopback на CMake + STM32F4 HAL (DWC2,
    OTG FS). Сборка: text 18000, data 28, bss 27320;
  - `tests/hardware/stm32f1/midi` (`1209:0006`, product `nyausb MIDI`,
    serial `STM32F1-MIDI`) — тот же loopback на CMake + STM32F1 CMSIS (USB FS
    device, PMA/BTABLE). Сборка: text 14508, data 16, bss 4908;
  - `tests/hardware/avr/midi` (`1209:0006`, product `nyausb MIDI`, serial
    `ATmega32U4-MIDI`) — тот же loopback на CMake + AVR CMSIS (AVR USB,
    single-bank). Сборка: text 15622, data 102, bss 800 → 902 Б RAM.

Проверено на Raspberry Pi (Raspberry Pi OS, kernel 6.18, aarch64) для всех
пяти плат (CH32V307, ESP32-S3, STM32F4, STM32F1, ATmega32U4): Linux
`snd-usb-audio` создаёт `/dev/snd/midiC2D0`; `amidi -l` показывает
`IO hw:2,0,0 nyausb MIDI MIDI 1`; dmesg отмечает fallback на MIDI 1.0.
`amidi -p hw:2,0,0 -S "90 3C 7F"` возвращает через `amidi -d` событие
`90 3C 7F`; несколько событий (`80 3C 00` и `B0 01 40`) возвращаются как
`80 3C 00 B0 01 40` — `MIDI TEST PASS`.

На Windows ESP32-S3-вариант также проверен через `winmm` (`midiIn`/`midiOut`):
устройство видно как `nyausb MIDI` (MIDI IN 1 шт., MIDI OUT 1 шт.), note-on
`90 3C 7F` и события `80 3C 00` + `B0 01 40` возвращаются в `midiIn`
— `MIDI TEST PASS`. (Проверки — USB-loopback smoke, без внешнего
MIDI-синтезатора.)
