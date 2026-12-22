# Audio UAC1

Функция `nyausb::audio` реализует USB Audio Class 1.0 (UAC1) с одним
AudioControl интерфейсом и опциональными AudioStreaming интерфейсами для
воспроизведения (ISO OUT) и записи (ISO IN). Исходник:
`src/functions/audio/audio.c`, публичный API — `include/nyausb/audio.h`.

Функция переносимая: использует только API ядра, не зависит от контроллера и
платформы, не выделяет динамическую память. PCM-формат фиксирован: 16-битный
signed little-endian, 1 или 2 канала, частота 44100 или 48000 Гц (задаётся
конфигурацией и объявляется хосту как одно дискретное значение).

## Интерфейсы и дескрипторы

| Элемент | Значение |
|---|---|
| AudioControl | class `0x01`, subclass `0x01`, 0 эндпоинтов |
| Playback AS | class `0x01`, subclass `0x02`: alt 0 (0 EP), alt 1 (ISO OUT) |
| Capture AS | class `0x01`, subclass `0x02`: alt 0 (0 EP), alt 1 (ISO IN) |
| PCM | Type I, 16 бит, subframe 2, 1/2 канала |
| Максимальный ISO-пакет | `ceil(sample_rate / 1000) * channels * 2`; 48 кГц stereo = 192 байта |

Топология AudioControl:

- playback: Input Terminal 1 (USB streaming, `0x0101`) → Feature Unit 2 →
  Output Terminal 3 (speaker, `0x0301`);
- capture: Input Terminal 4 (microphone, `0x0201`) → Feature Unit 5 →
  Output Terminal 6 (USB streaming, `0x0101`).

Feature Unit объявляет master mute (`0x01`) и volume (`0x02`) с
`bControlSize = 1`, `bmaControls[0] = 0x03`. Для каждого AS-интерфейса
выдаются AS General, Type I Format (одна частота, `bSamFreqType = 1`),
стандартный ISO endpoint (`bInterval = 1`) и class-specific CS endpoint
descriptor с поддержкой Sampling Frequency Control.

## Конфигурация

```c
typedef struct nyausb_audio_config {
    nyausb_rom_t interface_string; /* AudioControl interface string */
    nyausb_rom_t playback_string;  /* playback AS interface string */
    nyausb_rom_t capture_string;   /* capture AS interface string */
    uint8_t playback;              /* вкл. ISO OUT playback */
    uint8_t capture;               /* вкл. ISO IN capture */
    uint8_t playback_channels;     /* 1 или 2 */
    uint8_t capture_channels;      /* 1 или 2 */
    uint32_t sample_rate;          /* 44100 или 48000; 0 -> 48000 */
} nyausb_audio_config_t;
```

`nyausb_audio_config_defaults(&cfg)` включает оба направления, stereo и
48000 Гц. Должно быть включено хотя бы одно направление; иначе `nyausb_init()`
вернёт `NYAUSB_ERR_INVALID`. Размер буфера одного ISO-пакета задаётся
`NYAUSB_AUDIO_MAX_PACKET` (по умолчанию 192).

Callback-и передаются отдельной структурой `nyausb_audio_callbacks_t` в `nyausb_audio_init()`:

```c
typedef struct nyausb_audio_callbacks {
    void (*playback)(nyausb_audio_t *audio, void *user,
                     const uint8_t *data, uint16_t len);
    uint16_t (*capture)(nyausb_audio_t *audio, void *user,
                        uint8_t *data, uint16_t max_len);
    void (*control_changed)(nyausb_audio_t *audio, void *user,
                            bool capture_path, uint8_t mute, int16_t volume);
} nyausb_audio_callbacks_t;
```

- `playback` вызывается на каждый принятый ISO OUT пакет (данные валидны
  только на время вызова);
- `capture` должен заполнить очередной ISO IN пакет; возвращает число
  записанных байт (`<= max_len`), остаток буфера обнуляется функцией;
- `control_changed` уведомляет об изменении mute/volume для playback или
  capture (volume — signed 16-bit в единицах 1/256 дБ, 0 = 0 dB).

## Инициализация

```c
static nyausb_audio_t audio;
static nyausb_device_t dev;

static void app_init(void)
{
    nyausb_audio_config_t cfg;
    nyausb_audio_callbacks_t cb;

    nyausb_audio_config_defaults(&cfg);
    cfg.playback_channels = 2;
    cfg.capture_channels = 1;
    memset(&cb, 0, sizeof(cb));
    cb.playback = app_playback;
    cb.capture = app_capture;
    nyausb_audio_init(&audio, NULL, &cfg, &cb);

    nyausb_function_t *fns[] = { &audio.function };
    nyausb_init(&dev, backend, &device_cfg, fns, 1);
}
```

Поток запускается стандартным `SET_INTERFACE(as_iface, 1)` и
останавливается `SET_INTERFACE(as_iface, 0)`. При alt 0 эндпоинт
выключается ядром; при alt 1 функция взводит первый ISO-трансфер
(`nyausb_ep_read` для playback, `nyausb_ep_write` для capture).
`nyausb_audio_playback_active()` / `nyausb_audio_capture_active()` сообщают
текущее состояние потоков.

## Class-запросы UAC1

### Sampling frequency (endpoint recipient)

`bmRequestType = 0x22` (SET) / `0xA2` (GET), `wIndex = bEndpointAddress`
ISO-эндпоинта, `wValue = 0x0100` (CS = SAMPLING_FREQ_CONTROL, channel 0),
данные 3 байта little-endian (24-bit sample rate).

- `SET_CUR` принимает только сконфигурированную частоту; другое значение
  приводит к STALL;
- `GET_CUR` / `GET_MIN` / `GET_MAX` / `GET_RES` возвращают текущую частоту.

### Mute (Feature Unit, interface recipient)

`bmRequestType = 0x21` / `0xA1`, `wValue = 0x0100` (CS = MUTE, channel 0),
`wIndex = (EntityID << 8) | ac_interface`, данные 1 байт (`0`/`1`).

### Volume (Feature Unit, interface recipient)

`bmRequestType = 0x21` / `0xA1`, `wValue = 0x0200` (CS = VOLUME, channel 0),
`wIndex = (EntityID << 8) | ac_interface`, данные 2 байта signed little-endian
(1/256 дБ).

- `GET_MIN = 0x8100` (−127 дБ), `GET_MAX = 0x7F00` (+127 дБ),
  `GET_RES = 0x0100` (1 дБ);
- `SET_CUR` сохраняет значение и вызывает `control_changed`.

Функция передаёт хосту стандартный диапазон UAC1 −127…+127 дБ, а приложение
само сжимает слайдер 0…100 % в безопасный физический диапазон attenuation
(на ESP32-S3: 6…80 дБ, на STM32F411: 0…80 дБ). Это нужно потому, что Windows
кэширует диапазон громкости endpoint-а, и слайдер должен работать по всей
длине независимо от кэша.

Ядро для class-запросов к интерфейсу пропускает старший байт `wIndex`
(Entity ID), проверяя только номер интерфейса в младшем байте. Для vendor-
запросов к интерфейсу старший байт по-прежнему должен быть нулевым.

## Требования к бэкенду

Функция использует `NYAUSB_EP_TYPE_ISO` и один пакет на вызов
`nyausb_ep_write` / `nyausb_ep_read` (не более `wMaxPacketSize`). Бэкенд
должен:

- резервировать ISO-эндпоинты в `ep_reserve` (иначе `nyausb_init` вернёт
  `NYAUSB_ERR_UNSUPPORTED`);
- сообщать `NYAUSB_BACKEND_CAP_ISO` в `info`;
- выполнять периодические ISO-трансферы (для full-speed — один пакет на
  фрейм 1 мс) и присылать `NYAUSB_EVENT_EP_COMPLETE` после каждого пакета.

Mock backend поддерживает ISO при установленном `NYAUSB_BACKEND_CAP_ISO`.
DWC2-бэкенд поддерживает ISO (ESP32-S3 и STM32F4): для ISO IN в `DIEPTSIZ`
выставляется `MC=1`, TX FIFO загружается после `EPENA`, для ISO IN и ISO OUT
при перевзводе эндпоинта выставляется чётность следующего фрейма
(`SETEVENFR`/`SETODDFR`), а размер TX FIFO ISO IN выделяется под
`max_packet`. Остальные бэкенды (AVR, STM32F1, WCH32V307) ISO не поддерживают.

### Проверка на железе

- ESP32-S3 (`tests/hardware/esp32s3/audio`, плата sound analyzer, VID:PID
  `1209:0008`): UAC1 playback stereo 48 кГц (I2S → STA339BWS) и capture
  mono 48 кГц (ADC1_CH8) работают; громкость регулируется через UAC volume
  (слайдер 0…100 % сжимается в attenuation 6…80 дБ, верх ограничен −6 дБ).
  На ESP32-S3 нельзя вручную переопределять `USB_WRAP.otg_conf` после
  `usb_new_phy()` (вызывает периодические щелчки в аудиотракте) —
  подключение выполняется только через `DCTL.SDIS`.
- STM32F411 (`tests/hardware/stm32f4/audio`, VID:PID `1209:0009`): UAC1
  playback stereo 48 кГц (I2S2 → PCM5102A) и capture stereo 48 кГц
  (I2S1 → INMP441) работают; громкость регулируется программным затуханием
  0…80 дБ с шагом 3 дБ (слайдер 0…100 % сжимается в этот диапазон).

## Host-тесты

`tests/host/test_audio.c`, цель `nyausb.audio`:

- `test_descriptors` — полный configuration descriptor (190 байт для
  playback+capture stereo 48 кГц), проверка AC/AS дескрипторов, формата,
  терминалов, Feature Unit, ISO endpoint 192 байта и alt setting;
- `test_streaming` — `SET_INTERFACE` alt 1/0, ISO OUT пакеты в `playback`,
  ISO IN пакеты из `capture` (с zero-fill), deconfigure;
- `test_controls` — sampling frequency (`SET_CUR`, `GET_*`, неверная частота
  → STALL), mute/volume для playback и capture, диапазоны volume, неверный
  канал/unit → STALL.
