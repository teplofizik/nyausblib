# nyausb

Переносимая библиотека логики USB device для микроконтроллеров.

Цель проекта — отделить логику USB-устройства (enumeration, управляющие
трансферы, дескрипторы, функции/классы, составные устройства) от USB-стека и
контроллера конкретного производителя. Привязка к платформе сосредоточена в
бэкенде контроллера; ядро и функции не включают заголовки MCU/SDK и не зависят
от разрядности и объёма RAM конкретного чипа.

Текущий статус:

- ядро устройства, EP0 state machine, стандартные запросы, сборка дескрипторов,
  эндпоинты и составные устройства;
- функция CDC-ACM (`nyausb::cdc_acm`);
- виртуальный бэкенд/хост и host-тесты логики на ПК;
- conformance-девайс для проверки бэкендов/контроллеров и хост-скрипт для
  реального ПК;
- аппаратные бэкенды и остальные функции (`hid`, `msc`, `midi`, `audio`, ...)
  ещё не реализованы.

## Документация

- [Архитектура](docs/architecture.md)
- [ADR 0001: переносимое ядро и бэкенд контроллера](docs/adr/0001-portable-core-controller-backend.md)
- [Руководство по портированию и conformance-набор](docs/porting.md)
- [CDC-ACM](docs/functions/cdc_acm.md)

## Сборка и тесты на ПК

```sh
cmake -S . -B build -DNYAUSB_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Требуется CMake 3.20+ и компилятор C11. При подключении библиотеки как
подпроекта тесты по умолчанию выключены (`NYAUSB_BUILD_TESTS=OFF`); их можно
включить явно.

## Подключение

Как сабмодуль:

```cmake
add_subdirectory(external/nyausblib)
target_link_libraries(app PRIVATE
    nyausb::core
    nyausb::cdc_acm)
```

Через `FetchContent`:

```cmake
include(FetchContent)
FetchContent_Declare(nyausb
    GIT_REPOSITORY <url>
    GIT_TAG <tag-or-commit>)
FetchContent_MakeAvailable(nyausb)

target_link_libraries(app PRIVATE
    nyausb::core
    nyausb::cdc_acm)
```

Публичные цели имеют namespace `nyausb::`. Сейчас доступны:

| Цель | Назначение |
|---|---|
| `nyausb::core` | Переносимое ядро USB-устройства |
| `nyausb::cdc_acm` | Функция CDC-ACM (виртуальный COM-порт) |
| `nyausb::test_support` | Виртуальный бэкенд, хост и тестовая функция (только для host-тестов) |
| `nyausb::conformance_device` | Vendor-функция для проверки бэкенда/контроллера (тестовые прошивки и host-тесты) |

## Конфигурация

Лимиты задаются в `include/nyausb/config.h` и переопределяются compile
definitions или собственным заголовком через CMake-переменную
`NYAUSB_CONFIG_HEADER`.

Основные значения по умолчанию:

- `NYAUSB_MAX_FUNCTIONS=4`, `NYAUSB_MAX_INTERFACES=6`,
  `NYAUSB_MAX_ENDPOINTS=8`, `NYAUSB_MAX_STRINGS=8`;
- `NYAUSB_CONFIG_DESC_MAX=256`, `NYAUSB_EP0_PACKET_MAX=64`;
- `NYAUSB_CDC_ACM_RX_BUFFER_SIZE=128`, `NYAUSB_CDC_ACM_TX_BUFFER_SIZE=128`
  (минимум 64).

## Структура репозитория

```text
include/nyausb/      публичные заголовки: устройство, функции, бэкенд, ROM, контроль
src/core/            переносимое ядро устройства
src/functions/       переносимые USB-функции (пока cdc_acm)
tests/host/          тесты логики на ПК (nyausb.host, nyausb.cdc_acm, nyausb.conformance)
tests/host/support/  mock_backend, vhost, тестовая vendor-функция
tests/conformance/   conformance_device.[ch] для проверки бэкендов
tools/host/          conformance_usb.py (pyusb) для проверки на реальном ПК
docs/                архитектура, ADR, портирование, описание функций
```

Планируемые каталоги:

```text
src/functions/       hid, msc, midi, audio, net, vendor, ...
src/services/        переносимые протоколы поверх USB (avrisp, scsi, ...)
port/controller/     драйверы USB-контроллеров (dwc2, stm32_fsdev, avr_usb, ...)
port/soc/            платформенная обвязка SoC (часы, PHY, прерывания, пины)
tests/conformance/   общий набор проверок контракта бэкенда
tests/hardware/      тестовые прошивки для плат
tools/host/          хост-утилиты на libusb/pyusb
examples/            примеры приложений и плат
```

## Conformance-проверка бэкенда

1. Собрать тестовую прошивку с `nyausb::conformance_device` и выбранным
   бэкендом (прошивка должна периодически вызывать `nyausb_task()`).
2. На ПК установить pyusb и запустить:

   ```sh
   python tools/host/conformance_usb.py --vid 0x1209 --pid 0x0002
   ```

   При необходимости: `--timeout 1000`, `--skip-sof` (если контроллер не
   поддерживает SOF-события). Подробности протокола и сценариев —
   в [docs/porting.md](docs/porting.md).

## Ближайшие шаги

1. Бэкенд ESP32-S3 (DWC2) + проверка conformance-прошивки и smoke-тест CDC-ACM
   с реальным ПК.
2. Бэкенды STM32F4/F1, затем AVR/WCH32.
3. Функции HID, MIDI, MSC, Audio, network; AVRISP как сервис.
