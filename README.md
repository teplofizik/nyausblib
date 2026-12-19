# nyausb

Переносимая библиотека логики USB device для микроконтроллеров.

Цель проекта — отделить логику USB-устройства (enumeration, управляющие
трансферы, дескрипторы, функции/классы, составные устройства) от USB-стека и
контроллера конкретного производителя. Привязка к платформе сосредоточена в
бэкенде контроллера; ядро и функции не включают заголовки MCU/SDK и не зависят
от разрядности и объёма RAM конкретного чипа.

Текущий статус: **каркас ядра и host-тесты работают**. Реализованы ядро
устройства, EP0 state machine, стандартные запросы, сборка дескрипторов,
эндпоинты, виртуальный бэкенд/хост и набор тестов логики на ПК. Функции
(`cdc_acm`, `hid`, ...) и аппаратные бэкенды ещё не реализованы.

Документация:

- [Архитектура](docs/architecture.md)
- [ADR 0001: переносимое ядро и бэкенд контроллера](docs/adr/0001-portable-core-controller-backend.md)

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
target_link_libraries(app PRIVATE nyausb::core)
```

Через `FetchContent`:

```cmake
include(FetchContent)
FetchContent_Declare(nyausb
    GIT_REPOSITORY <url>
    GIT_TAG <tag-or-commit>)
FetchContent_MakeAvailable(nyausb)

target_link_libraries(app PRIVATE nyausb::core)
```

Публичные цели имеют namespace `nyausb::`. Сейчас доступны `nyausb::core` и
`nyausb::test_support` (только для host-тестов). Функции и бэкенды будут
добавляться отдельными целями.

## Конфигурация

Лимиты задаются в `include/nyausb/config.h` и переопределяются compile
definitions или собственным заголовком через CMake-переменную
`NYAUSB_CONFIG_HEADER`.

## Структура репозитория

```text
include/nyausb/      публичные заголовки: устройство, функции, бэкенд, ROM, контроль
src/core/            переносимое ядро устройства
tests/host/          тесты логики на ПК: виртуальный бэкенд и виртуальный хост
tests/host/support/  mock_backend, vhost, тестовая vendor-функция
docs/                архитектура, ADR, руководство по портированию
```

Планируемые каталоги:

```text
src/functions/       переносимые USB-функции (cdc_acm, hid, msc, midi, audio, ...)
src/services/        переносимые протоколы поверх USB (avrisp, scsi, ...)
port/controller/     драйверы USB-контроллеров (dwc2, stm32_fsdev, avr_usb, ...)
port/soc/            платформенная обвязка SoC (часы, PHY, прерывания, пины)
tests/conformance/   общий набор проверок контракта бэкенда
tests/hardware/      тестовые прошивки для плат
tools/host/          хост-утилиты на libusb/pyusb
examples/            примеры приложений и плат
```

## Ближайшие шаги

1. Функция CDC-ACM и её host-тесты.
2. Бэкенд ESP32-S3 (DWC2) + conformance-набор для бэкендов.
3. Бэкенды STM32F4/F1, затем AVR/WCH32.
