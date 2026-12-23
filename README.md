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
- функция HID (`nyausb::hid`): generic/boot HID с interrupt IN/OUT,
  report descriptor из ROM, class-запросы, `GET_REPORT`/`SET_REPORT`;
  host-тесты `nyausb.hid`; hardware smoke на ESP32-S3 (`1209:0004`),
  CH32V307 (`tests/hardware/wch32v307/hid`, `1209:0004`), STM32F4
  (`tests/hardware/stm32f4/hid`, `1209:0004`), STM32F1
  (`tests/hardware/stm32f1/hid`, `1209:0004`) и AVR/ATmega32U4
  (`tests/hardware/avr/hid`, `1209:0004`), Raspberry Pi: `hidraw`,
  feature GET/SET и эхо OUT→IN (AVR HID также проверен на Windows);
- функция MSC (`nyausb::msc`): Bulk-Only Transport + SCSI-подмножество для
  блочного устройства (INQUIRY, READ/WRITE(10), READ CAPACITY, REQUEST SENSE,
  MODE SENSE, TEST UNIT READY и др.), host-тесты `nyausb.msc`; hardware
  smoke на CH32V307 (`tests/hardware/wch32v307/msc`, `1209:0005`),
  ESP32-S3 (`tests/hardware/esp32s3/msc`, `1209:0005`), STM32F4
  (`tests/hardware/stm32f4/msc`, `1209:0005`), STM32F1
  (`tests/hardware/stm32f1/msc`, `1209:0005`) и AVR/ATmega32U4
  (`tests/hardware/avr/msc`, `1209:0005`), Raspberry Pi: `usb-storage`,
  RAM-диск 16×512, чтение/запись секторов;
- функция MIDI (`nyausb::midi`): USB MIDI 1.0 bulk IN/OUT, USB-MIDI event
  packets, host-тесты `nyausb.midi`; hardware smoke на CH32V307
  (`tests/hardware/wch32v307/midi`, `1209:0006`), ESP32-S3
  (`tests/hardware/esp32s3/midi`, `1209:0006`), STM32F4
  (`tests/hardware/stm32f4/midi`, `1209:0006`), STM32F1
  (`tests/hardware/stm32f1/midi`, `1209:0006`) и AVR/ATmega32U4
  (`tests/hardware/avr/midi`, `1209:0006`), Raspberry Pi: `snd-usb-audio`,
  `amidi`, эхо событий (на ESP32-S3 также Windows `winmm`);
- функция AVRISP mkII (`nyausb::avrisp`): V2 protocol поверх bulk IN/OUT
  (sign-on, параметры, программирование/чтение flash и EEPROM, fuse/lock,
  signature/osccal, chip erase, SPI multi), host-тесты `nyausb.avrisp`;
  hardware smoke на CH32V307 (`tests/hardware/wch32v307/avrisp`, `1209:0007`),
  ESP32-S3 (`tests/hardware/esp32s3/avrisp`, `1209:0007`), STM32F4
  (`tests/hardware/stm32f4/avrisp`, `1209:0007`), STM32F1
  (`tests/hardware/stm32f1/avrisp`, `1209:0007`) и AVR/ATmega32U4
  (`tests/hardware/avr/avrisp`, `1209:0007`), Raspberry Pi: `pyusb`
  V2-тест с эмулятором AVR-таргета;
- функция USBasp / TPI (`nyausb::usbasp`): протокол USBasp (fischl.de,
  nerdralph improved) поверх vendor control-запросов на EP0 (recipient
  DEVICE, без эндпоинтов): ISP (`CONNECT`/`TRANSMIT`/`READ/WRITEFLASH`/
  `READ/WRITEEEPROM`/`ENABLEPROG` с авто-снижением SCK/`SETLONGADDRESS`/
  `SETISPSCK`), TPI (`TPI_CONNECT`/`DISCONNECT`/`RAWREAD`/`RAWWRITE`/
  `READBLOCK`/`WRITEBLOCK`), `GETCAPABILITIES` (TPI), WCID `WINUSB`;
  host-тесты `nyausb.usbasp` (5 сценариев); родной VID:PID `16C0:05DC`
  (`www.fischl.de` / `USBasp`); прошивка ESP32-S3
  `tests/hardware/esp32s3/usbasp` — собрана, прошита, перечисляется с WCID
  и WinUSB, `tools/host/usbasp_smoke.py` проходит без таргета
  (`USBASP TEST PASS`); проверка с реальным AVR/ATtiny таргетом — впереди;
- функция Audio UAC1 (`nyausb::audio`): AudioControl + AudioStreaming
  интерфейсы, ISO OUT playback и ISO IN capture (PCM 16 бит, 44.1/48 кГц),
  sampling frequency, mute/volume, host-тесты `nyausb.audio`;
  hardware проверен на ESP32-S3 (`tests/hardware/esp32s3/audio`, `1209:0008`,
  I2S/STA339BWS + ADC-микрофон) и STM32F411 (`tests/hardware/stm32f4/audio`,
  `1209:0009`, I2S2/PCM5102A + I2S1/INMP441);
- функция RNDIS (`nyausb::rndis`): Remote NDIS over USB (CDC control +
  interrupt notification + bulk data), `REMOTE_NDIS_*` сообщения, OID
  QUERY/SET, инкапсуляция Ethernet-кадров, Microsoft OS Descriptors
  (`RNDIS`/`5162001`), host-тесты `nyausb.rndis`; hardware на ESP32-S3
  (`tests/hardware/esp32s3/rndis`, `1209:000C`): Remote NDIS Compatible Device,
  DHCP `192.168.4.2`, Wi-Fi STA + NAPT (ICMP/DNS/HTTP/HTTPS через NAT,
  ~40–55 КБ/с, DNS для клиентов — upstream или fallback `8.8.8.8`);
  RNDIS-донгл на CH32V307 (`tests/hardware/wch32v307/rndis`, `1209:000C`):
  встроенный 10BASE-T PHY/MAC (polled, цепочки DMA-дескрипторов, обход
  инверсной полярности PN через `PHY_MDIX`), кадры RNDIS ↔ Ethernet без
  IP-стека, Windows получает DHCP от LAN-роутера, проверен стабильный трафик
  ~1.45 ГБ без NDIS reset;
- функция CDC-NCM (`nyausb::ncm`): NTB16, class-запросы NCM, уведомления
  SPEED_CHANGE/NETWORK_CONNECTION, MS OS 1.0 `WINNCM` для штатного драйвера
  Windows `UsbNcm.sys`, host-тесты `nyausb.ncm`; hardware на CH32V307
  (`tests/hardware/wch32v307/ncm`, `1209:000D`): UsbNcm Host Device,
  DHCP `192.168.1.223`, ping/DNS/HTTPS, загрузка 1 МБ ~496 КБ/с;
- функция CDC-ECM (`nyausb::ecm`): один Ethernet-кадр на bulk-трансфер,
  уведомления SPEED_CHANGE/NETWORK_CONNECTION, `SET_ETHERNET_PACKET_FILTER`,
  host-тесты `nyausb.ecm`; hardware на CH32V307
  (`tests/hardware/wch32v307/ecm`, `1209:000E`): проверено на Raspberry Pi
  (Raspberry Pi OS, `cdc_ether`): `usb0` 192.168.1.224/24 по DHCP, ping
  шлюза/8.8.8.8, HTTPS, загрузка 1 МБ ~234 КБ/с (в Windows штатного драйвера
  ECM нет);
- функция CMSIS-DAP (`nyausb::cmsis_dap`): CMSIS-DAP HID v1 (64-байтные
  interrupt IN/OUT, vendor HID), команды DAP_Info/Connect/Transfer/
  TransferBlock/SWJ/SWD/JTAG, транспорт SWD/JTAG через колбэки; host-тесты
  `nyausb.cmsis_dap`; hardware smoke на ESP32-S3
  (`tests/hardware/esp32s3/cmsis_dap`, `1209:000F`, serial `ESP32S3-DAP`,
  SWD GPIO SWCLK=4/SWDIO=5/nRESET=6): HID-перечисление, DAP_Info/Connect/
  SWJ_Clock/SWJ_Sequence/SWJ_Pins/Disconnect, реальное чтение цели по SWD
  (DP IDCODE `0x2BA01477`, DP CTRL/STAT, AP IDR `0x24770011`, AP CSW); в
  OpenOCD 0.12 (`interface/cmsis-dap.cfg` + `cmsis_dap_vid_pid 0x1209 0x000f`,
  `transport select swd`) — подключение, halt/resume и чтение flash цели
  (AT32F403A с прошивкой `AT32F403A-CDC`);
- виртуальный бэкенд/хост и host-тесты логики на ПК;
- conformance-девайс для проверки бэкендов/контроллеров и хост-скрипт для
  реального ПК;
- бэкенд ESP32-S3 (DWC2, full-speed device): на реальном железе проверены
  перечисление и CDC-ACM эхо (13/64/100/300 байт), а также полный
  conformance-набор (9/9 сценариев) через vendor-устройство `1209:0002`;
- бэкенд ESP32-S2 (тот же DWC2-слой, full-speed device): SoC-обвязка
  `port/soc/esp32s2/`, проверен на LOLIN S2 Mini (`lolin_s2_mini`,
  PlatformIO/ESP-IDF 5.5.0): conformance (`tests/hardware/esp32s2/conformance`,
  `1209:0002`, `ESP32S2-CONF`, RAM 12560 Б / flash 197406 Б) — 9/9 сценариев,
  0 ошибок; CDC-ACM echo (`tests/hardware/esp32s2/cdc_acm`, `1209:0001`,
  serial `ESP32S2-CDC`, RAM 11816 Б / flash 198034 Б, Windows COM90) —
  `cdc_echo.py` 13/64/100/300 байт, 4/4;
- **ESP32-C3 и ESP32-C6 не поддерживаются** как USB-device для nyausb: у них
  нет USB OTG (`SOC_USB_OTG_SUPPORTED` отсутствует, есть только фиксированный
  USB-Serial/JTAG без программируемых эндпоинтов);
- общий контроллерный DWC2-слой (`port/controller/dwc2/`) и бэкенд STM32F4
  (`port/soc/stm32f4/`): на STM32F411CEU6 conformance-набор проходит 9/9,
  CDC-эхо 13/64/100/300 байт работает;
- бэкенд AVR (ATmega32U4, Arduino Pro Micro 16 МГц): на реальном железе
  conformance-набор проходит 9/9, CDC-эхо 13/64/100/300 байт работает,
  вход в загрузчик по 1200 bps touch проверен;
- общий контроллерный слой STM32 USB FS (`port/controller/stm32_usb_fs/`,
  PMA + BTABLE) и бэкенд STM32F1 (`port/soc/stm32f1/`): на STM32F103C8/CB
  conformance-набор проходит 9/9, CDC-эхо 13/64/100/300 байт работает;
- бэкенд STM32WB55 (`port/soc/stm32wb55/`, тот же контроллерный слой в режиме
  байтовой PMA 1024 Б и 16-битных регистров): USB 48 МГц от HSI48 + CRS без
  зависимости от внешнего кварца; на STM32WB55 Black Pill conformance-набор
  проходит 9/9, CDC-эхо 13/64/100/300 байт работает (4/4);
- бэкенд AT32F403A (`port/soc/at32f403a/`, тот же слой STM32 USB FS в режиме
  PMA 512 Б): USB 48 МГц от внутреннего HICK + ACC без зависимости от кварца,
  PA11/PA12 MUX, D+ pull-up через `USB->cfg.puo`; на AT32F403ACGU7 Black Pill
  conformance-набор проходит 9/9, CDC-эхо 13/64/100/300 байт — 4/4 (прошивка
  через встроенный USB DFU);
- бэкенд K1986BE92FI / MDR1211FI (`port/controller/milandr_usb/` +
  `port/soc/k1986be92fi/`): собственный контроллерный слой Milandr MDR USB
  (SEP0 — EP0, SEP1..SEP3 — три non-control endpoint, пакет 64 Б, без ISO),
  USB 48 МГц от HSE 8 МГц ×6 через `USB_PLL` (CPU на HSI 8 МГц); на
  K1986BE92FI-Mini conformance-набор проходит 9/9, CDC-эхо 13/64/100/300
  байт — 4/4 (прошивка через CMSIS-DAP/OpenOCD `target/mdr32f9q2i.cfg`);
- общий контроллерный слой WCH USBFS (`port/controller/wch_usbfs/`) и бэкенд
  CH32V307 (`port/soc/wch32v307/`): на CH32V307 conformance-набор проходит
  9/9, CDC-эхо 13/64/100/300 байт работает;
- аппаратные бэкенды ESP32-S3, ESP32-S2 (проверен на S2 Mini), STM32F4,
  AVR, STM32F1, STM32WB55, AT32F403A, K1986BE92FI, WCH32V307 реализованы; на ESP32-S3/STM32F411/CH32V307 и
  Raspberry Pi проверены функции CDC-ACM, HID, MSC, MIDI, AVRISP, Audio UAC1,
  RNDIS, CDC-NCM и CDC-ECM (USBasp/TPI — протокол без AVR-таргета проверен на
  ESP32-S3); ISO-эндпоинты в DWC2 поддерживаются.

## Родные VID/PID устройств

Для устройств, у которых есть «родной» прототип и штатный софт, ниже указаны
VID/PID оригинала. Функции nyausb реализуют протокол; VID/PID и строки
задаются приложением в `nyausb_device_config_t`. Чтобы устройство увидел
штатный софт (avrdude, Atmel Studio, OpenOCD/pyOCD/Keil), нужно указать
родные VID/PID (и строки, если софт их проверяет):

| Устройство / функция | Родной VID:PID | Строки и примечания | Штатный софт | В тестовых прошивках |
|---|---|---|---|---|
| AVRISP mkII (`nyausb::avrisp`) | `03EB:2104` | Atmel; производитель `ATMEL`, продукт `AVRISP mkII` | avrdude `-c avrisp2` / `avrispmkII`, Atmel Studio | `1209:0007` |
| USBasp ISP + TPI (`nyausb::usbasp`) | `16C0:05DC` | shared V-USB PID; производитель `www.fischl.de`, продукт `USBasp` — avrdude проверяет обе строки; старый PID `03EB:C7B4` | avrdude `-c usbasp` | `16C0:05DC` (родной, в `tests/hardware/esp32s3/usbasp`) |
| CMSIS-DAP / DAPLink (`nyausb::cmsis_dap`) | `0D28:0204` | mbed DAPLink; строка продукта должна содержать `CMSIS-DAP`, HID usage page `0xFF00` | OpenOCD, pyOCD, Keil MDK, ARM DS | `1209:000F` |

Функции, работающие через стандартные классы USB (CDC-ACM, HID, MSC, MIDI,
Audio UAC1, CDC-ECM/NCM, RNDIS), собственного VID/PID не требуют: штатные
драйверы ОС привязываются по классу/интерфейсу (а для RNDIS/NCM/WinUSB — по
Microsoft OS Descriptors). В тестовых прошивках для них используется диапазон
pid.codes `1209:0001`..`1209:000F` (`CDC 0001`, `conformance 0002`, `HID 0004`,
`MSC 0005`, `MIDI 0006`, `AVRISP 0007`, `Audio 0008/0009`, `RNDIS 000C`,
`NCM 000D`, `ECM 000E`, `CMSIS-DAP 000F`).

## Документация

Единая конвенция API функций (`*_config_t`, `*_callbacks_t`,
`*_init(obj, user, config, callbacks)`), общая идентификация устройства
в `nyausb_device_config_t` и абстракция строк/дескрипторов через
`nyausb_rom_t` описаны в [docs/architecture.md](docs/architecture.md).

- [Архитектура](docs/architecture.md)
- [ADR 0001: переносимое ядро и бэкенд контроллера](docs/adr/0001-portable-core-controller-backend.md)
- [Руководство по портированию и conformance-набор](docs/porting.md)
- [CDC-ACM](docs/functions/cdc_acm.md)
- [HID](docs/functions/hid.md)
- [MSC](docs/functions/msc.md)
- [MIDI](docs/functions/midi.md)
- [AVRISP mkII](docs/functions/avrisp.md)
- [USBasp / TPI](docs/functions/usbasp.md)
- [Audio UAC1](docs/functions/audio.md)
- [RNDIS](docs/functions/rndis.md)
- [CDC-NCM](docs/functions/ncm.md)
- [CDC-ECM](docs/functions/ecm.md)
- [CMSIS-DAP](docs/functions/cmsis_dap.md)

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
| `nyausb::hid` | Функция HID (клавиатура/мышь/произвольный HID) |
| `nyausb::msc` | Функция Mass Storage (BOT + SCSI, блочное устройство) |
| `nyausb::midi` | Функция USB MIDI 1.0 (bulk IN/OUT) |
| `nyausb::avrisp` | Функция AVRISP mkII (V2 protocol, bulk IN/OUT) |
| `nyausb::usbasp` | Функция USBasp + TPI (vendor control EP0, ISP/TPI, WCID) |
| `nyausb::audio` | Функция USB Audio UAC1 (ISO playback/capture) |
| `nyausb::rndis` | Функция RNDIS (USB Ethernet-адаптер) |
| `nyausb::ncm` | Функция CDC-NCM (USB Ethernet-адаптер, NTB16) |
| `nyausb::ecm` | Функция CDC-ECM (USB Ethernet-адаптер) |
| `nyausb::cmsis_dap` | Функция CMSIS-DAP (отладочный пробник SWD/JTAG, HID v1) |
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
  (минимум 64);
- `NYAUSB_HID_CTRL_BUFFER_SIZE=64`, `NYAUSB_HID_IN_BUFFER_SIZE=64`,
  `NYAUSB_HID_OUT_BUFFER_SIZE=64` (можно уменьшить для простого HID на AVR);
- `NYAUSB_AUDIO_MAX_PACKET=192` — буфер одного ISO-пакета Audio (192 байта
  для 48 кГц stereo 16 бит).

## Структура репозитория

```text
include/nyausb/      публичные заголовки: устройство, функции, бэкенд, ROM, контроль
src/core/            переносимое ядро устройства
src/functions/       переносимые USB-функции (cdc_acm, hid, msc, midi, avrisp, audio, rndis, ncm, ecm, cmsis_dap)
tests/host/          тесты логики на ПК (nyausb.host, nyausb.cdc_acm, nyausb.conformance, nyausb.hid, nyausb.msc, nyausb.midi, nyausb.avrisp, nyausb.audio, nyausb.rndis, nyausb.ncm, nyausb.ecm, nyausb.cmsis_dap)
tests/host/support/  mock_backend, vhost, тестовая vendor-функция
tests/conformance/   conformance_device.[ch] для проверки бэкендов
tests/hardware/      прошивки: esp32s2/, esp32s3/, stm32f4/, stm32f1/, stm32wb55/, at32f403a/, k1986be92fi/, avr/, wch32v307/ (conformance, cdc_acm, esp32s3/hid, esp32s3/audio, esp32s3/cmsis_dap, stm32f4/audio)
port/controller/dwc2/ общий контроллерный слой Synopsys DWC2 (slave, без DMA)
port/controller/avr_usb/ контроллерный слой AVR USB (single-bank, polling FIFO)
port/controller/stm32_usb_fs/ контроллерный слой STM32 USB FS (PMA + BTABLE, режимы F1 и WB)
port/controller/wch_usbfs/ контроллерный слой WCH USBFS (UEPn_DMA + SRAM-буферы, whole-transfer IN/OUT)
port/controller/milandr_usb/ контроллерный слой Milandr MDR USB (SEP0..SEP3, FIFO, SIS/SIM, HSCR)
port/soc/esp32s2/    SoC-обвязка ESP32-S2 (DWC2, internal PHY)
port/soc/esp32s3/    SoC-обвязка ESP32-S3
port/soc/stm32f4/    SoC-обвязка STM32F4 (CMSIS, OTG FS)
port/soc/stm32f1/    SoC-обвязка STM32F1 (USB FS, PA11/PA12, NVIC)
port/soc/stm32wb55/  SoC-обвязка STM32WB55 (HSI48 + CRS, VDDUSB, DPPU, PA11/PA12 AF10)
port/soc/at32f403a/  SoC-обвязка AT32F403A (HICK 48 МГц + ACC, PA11/PA12 MUX, D+ pull-up через cfg.puo)
port/soc/k1986be92fi/ SoC-обвязка K1986BE92FI (HSE 8 МГц ×6 USB_PLL = 48 МГц, MDR USB, NVIC USB_IRQn)
port/soc/atmega32u4/ SoC-обвязка ATmega32U4 (PLL 48 МГц, USB_GEN/USB_COM)
port/soc/wch32v307/  SoC-обвязка CH32V307 (WCH USBFS, RCC, PFIC/NVIC)
tools/host/          conformance_usb.py (pyusb), cdc_echo.py (pyserial), hid_smoke.py (Windows HID API), avrisp_smoke.py (pyusb V2), avrisp_probe.py (реальный AVR), usbasp_smoke.py (USBasp/TPI)
docs/                архитектура, ADR, портирование, описание функций
```

## ESP32-S2 (DWC2 USB OTG)

SoC-обвязка `port/soc/esp32s2/nyausb_backend_esp32s2.[ch]` использует общий
DWC2-слой; размер FIFO уточняется из `GHWCFG3.dfifodepth`. Conformance-проект
`tests/hardware/esp32s2/conformance` (`lolin_s2_mini`, ESP-IDF 5.5.0)
собирается и прошивается; RAM 12560 Б, flash 197406 Б. Проверено на LOLIN
S2 Mini:

```sh
pio run -d tests/hardware/esp32s2/conformance -e esp32s2 -t upload
python tools/host/conformance_usb.py --vid 0x1209 --pid 0x0002
```

`1209:0002`, serial `ESP32S2-CONF`; Windows привязывает WinUSB, скрипт
проходит все 9 сценариев (`9 case(s), 0 failure(s)`: ping/info, control
payload, read_pattern, loopback, backpressure, discard_rx, halt/clear OUT/IN,
periodic interrupt).

CDC-ACM echo-прошивка: `tests/hardware/esp32s2/cdc_acm` (`1209:0001`, serial
`ESP32S2-CDC`, RAM 11816 Б, flash 198034 Б) — Windows создаёт COM-порт
(COM90); `tools/host/cdc_echo.py --vid 0x1209 --pid 0x0001`:

```sh
pio run -d tests/hardware/esp32s2/cdc_acm -e esp32s2 -t upload
python tools/host/cdc_echo.py --vid 0x1209 --pid 0x0001
```

Результат: `PASS cdc_echo_13/64/100/300`, `4 size(s), 0 failure(s)`.

**ESP32-C3 и ESP32-C6 не подходят для nyausb:** у них нет USB OTG
(`SOC_USB_OTG_SUPPORTED` отсутствует в `soc_caps.h`), есть только
фиксированный USB-Serial/JTAG контроллер без программируемых эндпоинтов.

## ESP32-S3: сборка и проверка

Проекты PlatformIO:

```sh
cd tests/hardware/esp32s3/cdc_acm
pio run -e esp32s3 -t upload      # UART-порт платы, по умолчанию COM45
```

CDC-прошивка (`1209:0001`) определяется Windows как COM-порт (usbser.sys)
и возвращает отправленные данные (эхо). Общая проверка для любой платы
(Python + pyserial): `--port` можно не указывать — порт ищется по VID/PID.

```sh
python tools/host/cdc_echo.py --port COM49
# или: python tools/host/cdc_echo.py --vid 0x1209 --pid 0x0001
```

Conformance-прошивка (`tests/hardware/esp32s3/conformance`, `1209:0002`) —
vendor-устройство. Для работы с ней на Windows нужен WinUSB/libusb-драйвер
для vendor-интерфейса (например, через Zadig или WinUSB INF), а для Python —
пакеты `pyusb` и `libusb` (DLL `libusb-1.0.dll` должна быть доступна в PATH):

```sh
python tools/host/conformance_usb.py --vid 0x1209 --pid 0x0002
```

На ESP32-S3 скрипт проходит 9/9 сценариев.

HID smoke-прошивка (`tests/hardware/esp32s3/hid`, `1209:0004`) —
vendor-defined HID с 8-байтными Input/Output/Feature отчётами без Report ID:
OUT-отчёт эхом возвращается в IN, Feature-отчёт доступен через
`GET_REPORT`/`SET_REPORT`. Проверка на Windows (HID API через `ctypes`):

```sh
python tools/host/hid_smoke.py --vid 0x1209 --pid 0x0004
```

Устройство определяется Windows как HIDClass, feature-отчёт и эхо
OUT→IN проходят (0 ошибок). Подробности — в [docs/functions/hid.md](docs/functions/hid.md).

MSC/MIDI/AVRISP smoke-прошивки (`tests/hardware/esp32s3/{msc,midi,avrisp}`,
`1209:0005`/`1209:0006`/`1209:0007`) собираются тем же PlatformIO и проверены
на Raspberry Pi по нативному USB (CH343 — UART для прошивки с ПК):
MSC — `usb-storage`, `/dev/sda`, RAM-диск 16×512 (начальный паттерн и
запись/чтение секторов); MIDI — `snd-usb-audio`, `amidi`, эхо событий
`90 3C 7F` и `80 3C 00 B0 01 40`; AVRISP — `pyusb` V2-тест с встроенным
эмулятором AVR-таргета (flash/EEPROM, signature `1E 95 0F`, erase, ZLP,
SPI_MULTI). HID на ESP32-S3 также прошёл `hidraw`-тест на RPi. На Windows
(ESP32-S3, `1209:0007`, WinUSB + x64 `libusb-1.0.dll`) V2-набор подтверждён
скриптом `python tools/host/avrisp_smoke.py --vid 0x1209 --pid 0x0007`
(`AVRISP TEST PASS`).

Прошивка с **реальными ISP-пинами** `tests/hardware/esp32s3/avrisp_hw`
(bit-bang SPI + RESET: GPIO4=SCK, GPIO5=MOSI, GPIO6=MISO, GPIO7=RESET)
проверена на Arduino Nano (ATmega328P 5 В через делитель 1к/2к на MISO):
`python tools/host/avrisp_probe.py` читает signature `1E 95 0F`, fuses
`FF DA FD` и flash; полный цикл (бэкап 32 КБ, chip erase, страничное
программирование, verify, восстановление исходного flash) проходит.

Прошивка **USBasp + TPI** `tests/hardware/esp32s3/usbasp` (тот же board-файл
PlatformIO, `upload_port = COM45`): vendor control EP0, без эндпоинтов, родной
VID:PID `16C0:05DC` (`www.fischl.de` / `USBasp`), WCID `WINUSB`; пины
GPIO4=SCK/TPICLK, GPIO5=MOSI/TPIDATA (open-drain для TPI), GPIO6=MISO,
GPIO7=RESET. Сборка/прошивка:

```sh
pio run -d tests/hardware/esp32s3/usbasp -e esp32s3
pio run -d tests/hardware/esp32s3/usbasp -e esp32s3 -t upload
python tools/host/usbasp_smoke.py --vid 0x16C0 --pid 0x05DC
```

На Windows устройство перечисляется как `USBasp` с автоматическим WinUSB по
WCID; `usbasp_smoke.py` без AVR-таргета проходит (`USBASP TEST PASS`):
`GETCAPABILITIES=0x01`, ISP/TPI запросы и OUT-стадии, `ENABLEPROG=1` после
авто-снижения SCK. С реальным AVR/ATtiny таргетом проверка впереди; XMEGA
(PDI) USBasp/TPI не поддерживает. Подробности —
в [docs/functions/usbasp.md](docs/functions/usbasp.md).
Подробности —
в [docs/functions/msc.md](docs/functions/msc.md),
[docs/functions/midi.md](docs/functions/midi.md),
[docs/functions/avrisp.md](docs/functions/avrisp.md).

### STM32F4 (STM32F411, OTG FS)

```sh
cmake -S tests/hardware/stm32f4/conformance -B build-stm32f4 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/tests/hardware/stm32f4/conformance/cmake/gcc-arm-none-eabi.cmake \
  -DSTM32F4_CUBE_DIR=<path-to-stm32f411-usb-audio>
cmake --build build-stm32f4
st-flash --reset write build-stm32f4/nyausb_stm32f4_conformance.bin 0x08000000
```

CDC-эхо (`1209:0001`): тот же рецепт с каталогом `tests/hardware/stm32f4/cdc_acm`
и файлом `nyausb_stm32f4_cdc_acm.bin`; проверка — `python tools/host/cdc_echo.py --vid 0x1209 --pid 0x0001`.
При отсутствии NRST после `st-flash` сбросить МК через
`openocd -f interface/stlink.cfg -f target/stm32f4x.cfg -c "init; reset run; exit"`.

Прошивка рассчитана на STM32F411 с HSE 25 МГц (SYSCLK 96 МГц, USB 48 МГц).
При использовании HAL приложение должно определить `SysTick_Handler`
(вызывающий `HAL_IncTick()`), иначе `HAL_Init()` включит SysTick и попадёт в
стандартный бесконечный обработчик. После прошивки устройство появляется как
`1209:0002` (`STM32F4-CONF`) и проходит тот же `conformance_usb.py` (9/9).

Донглы новых функций (`tests/hardware/stm32f4/{hid,msc,midi,avrisp}`,
`1209:0004`/`1209:0005`/`1209:0006`/`1209:0007`) собираются той же схемой
CMake + HAL и прошиваются через ST-Link (`st-flash --reset write
<path>/nyausb_stm32f4_<fn>.bin 0x08000000`). Все четыре проверены на
Raspberry Pi по нативному USB: HID (`hidraw`), MSC (`usb-storage`,
`/dev/sda`, RAM-диск 16×512), MIDI (`amidi`, эхо событий) и AVRISP
(`pyusb` V2-тест с эмулятором AVR-таргета). Для STM32F4 MSC в главном
цикле нужен `HAL_Delay(1)`: без него первый `READ(10)` на 512 байт после
перечисления зависает после первого 64-байтного IN-пакета до USB reset.
Подробности — в [docs/functions/msc.md](docs/functions/msc.md) и других
документах функций.

### STM32F1 (STM32F103C8/CB, USB FS device)

```sh
cmake -S tests/hardware/stm32f1/conformance -B build-stm32f1 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/tests/hardware/stm32f1/cmake/gcc-arm-none-eabi.cmake \
  -DSTM32F1_CUBE_DIR=<path-to-core103-source>
cmake --build build-stm32f1
st-flash --reset write build-stm32f1/nyausb_stm32f1_conformance.bin 0x08000000
```

`STM32F1_CUBE_DIR` указывает на каталог с `CMSIS/ST/STM32F10x` (например,
`smart_archive_controller/main/source/core103/source`). Если в нём нет
GCC-заголовка `cmsis_gcc.h`, CMake автоматически ищет его в
`../../base/source/FreeRTOS/CMSIS_RTOS` или принимает
`-DSTM32F1_CMSIS_COMPAT_DIR=<dir>`. CMSIS `SystemInit()` настраивает
72 МГц от HSE 8 МГц и USB 48 МГц (`USBPRE=0`); бэкенд включает GPIOA/USB,
PA11/PA12 (AF push-pull) и векторы `USB_LP_CAN1_RX0`/`USB_HP_CAN1_TX`.
При отсутствии NRST после `st-flash` нужен
`openocd -f interface/stlink.cfg -f target/stm32f1x.cfg -c "init; reset run; exit"`.
На Blue Pill pull-up на D+ аппаратный, поэтому после смены прошивки для
нового перечисления нужно один раз передёрнуть USB-кабель (программный
импульс disconnect на PA12 на этой плате не сбрасывает кэш Windows).

Conformance-прошивка (`tests/hardware/stm32f1/conformance`, `1209:0002`,
`STM32F1-CONF`) проходит `tools/host/conformance_usb.py` 9/9, CDC-прошивка
(`tests/hardware/stm32f1/cdc_acm`, `1209:0001`, `STM32F1-CDC`) —
`tools/host/cdc_echo.py` 4/4 (13/64/100/300 байт).

Донглы новых функций (`tests/hardware/stm32f1/{hid,msc,midi,avrisp}`,
`1209:0004`..`1209:0007`, serial `STM32F1-*`) собираются тем же CMake и
прошиваются через ST-Link (`st-flash --reset write <bin> 0x08000000`). Все
четыре проверены на Raspberry Pi: HID (`hidraw`), MSC (`usb-storage`,
`/dev/sda`, RAM-диск 16×512), MIDI (`amidi`), AVRISP (`pyusb`, эмулятор
AVR-таргета). После смены прошивки на Blue Pill аппаратный pull-up не даёт
хосту увидеть disconnect; на Linux перечисление принудительно обновляется
сбросом порта (`USBDEVFS_RESET`, ioctl `0x5514`) — ядро пишет `device
firmware changed` и заново читает дескрипторы.

### STM32WB55 (Black Pill, USB FS device)

```sh
cmake -S tests/hardware/stm32wb55/conformance -B build-stm32wb55 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/tests/hardware/stm32wb55/cmake/gcc-arm-none-eabi.cmake \
  -DSTM32WB_CUBE_DIR=<path-to-cmsis_device_wb-or-STM32CubeWB>
cmake --build build-stm32wb55
st-flash write build-stm32wb55/nyausb_stm32wb55_conformance.bin 0x08000000
openocd -f interface/stlink.cfg -f target/stm32wbx.cfg \
  -c "init; reset run; exit"
```

`STM32WB_CUBE_DIR` указывает либо на репозиторий `cmsis_device_wb`
(`Include/stm32wb55xx.h`, `Source/Templates/...`, `CMSIS/Include/core_cm4.h`),
либо на корень `STM32CubeWB` (тогда путь к CMSIS-ядру ищется в
`Drivers/CMSIS/Include`). Бэкенд `port/soc/stm32wb55/` тактирует USB от
**HSI48 + CRS** (подстройка по USB SOF), поэтому номинал внешнего кварца не
нужен; SYSCLK в тестовых прошивках — HSI16. `st-flash --reset` на плате без
NRST не сбрасывает — после записи используется `openocd ... -c "init; reset
run; exit"` (цель `stm32wbx.cfg`).

На STM32WB55 Black Pill conformance-прошивка (`tests/hardware/stm32wb55/conformance`,
`1209:0002`, `STM32WB55-CONF`) проходит `tools/host/conformance_usb.py` 9/9,
CDC-прошивка (`tests/hardware/stm32wb55/cdc_acm`, `1209:0001`,
`STM32WB55-CDC`) — `tools/host/cdc_echo.py` 4/4 (13/64/100/300 байт).
На проверенной плате SRAM2 (`0x20030000–0x2003FFFF`) недоступна (bus fault),
поэтому линкер-скрипты используют SRAM1 192 КБ и стек на `0x20030000`.
Для `pyusb` на Windows нужна x64-версия `libusb-1.0.dll`.

### AT32F403ACGU7 (Black Pill, USB FS device, DFU)

```sh
cmake -S tests/hardware/at32f403a/conformance -B build-at32f403a -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/tests/hardware/at32f403a/cmake/gcc-arm-none-eabi.cmake \
  -DAT32_CUBE_DIR=<path-to-AT32F403A_407_Firmware_Library>
cmake --build build-at32f403a
```

Прошивка — через встроенный **USB DFU** загрузчик AT32 (ST-Link не нужен):
зажать BOOT0/KEY при сбросе, устройство определяется как `2e3c:df11`
(для Windows один раз ставится WinUSB-драйвер через Zadig), затем:

```sh
dfu-util -d 2e3c:df11 -a 0 -s 0x08000000:leave \
  -D build-at32f403a/nyausb_at32f403a_conformance.bin
```

Бэкенд `port/soc/at32f403a/` использует внутренний HICK 48 МГц + ACC (внешний
кварц не нужен) и переиспользует контроллерный слой `stm32_usb_fs` в режиме
`pma_access=2` (PMA 512 Б, база `0x40005C00`). `AT32_CUBE_DIR` указывает на
корень `AT32F403A_407_Firmware_Library` (`libraries/cmsis/cm4` и
`libraries/drivers/inc`); минимальный `at32f403a_407_conf.h` лежит в
`tests/hardware/at32f403a/inc/`. Conformance-прошивка (`1209:0002`,
`AT32F403A-CONF`) проходит `tools/host/conformance_usb.py` 9/9, CDC-прошивка
(`tests/hardware/at32f403a/cdc_acm`, `1209:0001`, `AT32F403A-CDC`) —
`tools/host/cdc_echo.py` 4/4 (13/64/100/300 байт). Подробности —
в `tests/hardware/at32f403a/README.md` и [docs/porting.md](docs/porting.md).

### K1986BE92FI (MDR1211FI, MDR USB FS device)

```sh
cmake -S tests/hardware/k1986be92fi/conformance -B build-k1986 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/tests/hardware/k1986be92fi/cmake/gcc-arm-none-eabi.cmake \
  -DMDR32_CUBE_DIR=<path-to-common>
cmake --build build-k1986
openocd -f interface/cmsis-dap.cfg -c "transport select swd" \
  -f target/mdr32f9q2i.cfg \
  -c "program build-k1986/nyausb_k1986be92fi_conformance.bin 0x08000000 verify reset exit"
```

`MDR32_CUBE_DIR` указывает на каталог `common` примеров
`K1986BE92FI-Mini_usb_examples` (`Drivers/CMSIS`, `Drivers/SPL/inc`,
`Startup/startup_gcc_MDR32F9Q2I.s`). Перед сборкой нужен `arm-none-eabi-gcc`.
Бэкенд `port/soc/k1986be92fi/` использует собственный контроллерный слой
`port/controller/milandr_usb/` (SEP0 — EP0, SEP1..SEP3 — три non-control
endpoint, пакет 64 Б, без ISO) и тактирует USB от **HSE 8 МГц ×6 = 48 МГц**
через `USB_PLL` (`USB_CLOCK = CLK_EN | C2_SEL | HSEdiv1`,
`PLL_CONTROL = PLL_USB_ON | MUL6`), CPU остаётся на HSI 8 МГц. Линкер
`MDR32F9Q2I.ld` — 128K flash / 32K RAM. Прошивка через CMSIS-DAP или ST-Link
(OpenOCD `target/mdr32f9q2i.cfg`). После перепрошивки на Windows может
понадобиться `openocd ... -c "init" -c "reset run" -c exit` (или переподключить
USB), чтобы драйвер стартовал на чистом перечислении. Conformance-прошивка
(`1209:0002`, `K1986BE92FI-CONF`) проходит `tools/host/conformance_usb.py`
9/9, CDC-прошивка (`tests/hardware/k1986be92fi/cdc_acm`, `1209:0001`,
`K1986BE92FI-CDC`) — `tools/host/cdc_echo.py` 4/4 (13/64/100/300 байт).
Подробности — в `tests/hardware/k1986be92fi/README.md` и
[docs/porting.md](docs/porting.md).

### WCH32V307 (CH32V307VCT6, USBFS device)

```sh
cmake -S tests/hardware/wch32v307/conformance -B build-wch32v307 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/tests/hardware/wch32v307/cmake/riscv-wch-elf.cmake \
  -DWCH_TOOLCHAIN_DIR="C:/MounRiver/MounRiver_Studio3/resources/app/resources/win32/components/WCH/Toolchain/RISC-V Embedded GCC12/bin"
cmake --build build-wch32v307
```

SDK автоматически распаковывается из
`C:/MounRiver/MounRiver_Studio3/.../CH32V307VCT.zip` (или задаются
`-DWCH32_SDK_ZIP=<zip>` / `-DWCH32_SDK_DIR=<extracted>`). Прошивка — MounRiver
OpenOCD (WCH-Link в режиме RV, конфиг `wch-riscv.cfg`; путь к ELF передавать
с прямыми слэшами):

```sh
openocd -f <MounRiver>/OpenOCD/bin/wch-riscv.cfg -c "init" -c "halt" \
  -c "program <path>/build-wch32v307/nyausb_wch32v307_conformance verify reset exit"
```

Для проверки USB device кабель должен быть подключён к **USBFS-разъёму самой
платы CH32V307**, а не только к WCH-Link (у WCH-Link свой USB и UART COM33).
Бэкенд включает USBFS-контроллер и pull-up программно (`DEV_PU_EN`), поэтому
после перепрошивки перечисление происходит без переподключения кабеля.
Conformance-прошивка (`1209:0002`, `WCH32V307-CONF`) проходит 9/9,
CDC-прошивка (`1209:0001`, `WCH32V307-CDC`) — `cdc_echo.py` 4/4.
RNDIS-донгл (`tests/hardware/wch32v307/rndis`, `1209:000C`, встроенный
10BASE-T PHY) собирается так же; подробности и особенности отладки —
в [docs/functions/rndis.md](docs/functions/rndis.md). NCM-донгл
(`tests/hardware/wch32v307/ncm`, `1209:000D`, `bcdDevice=0x0101`) —
в [docs/functions/ncm.md](docs/functions/ncm.md). ECM-донгл
(`tests/hardware/wch32v307/ecm`, `1209:000E`, проверен на Raspberry Pi) —
в [docs/functions/ecm.md](docs/functions/ecm.md).

Донглы новых функций собираются по той же схеме CMake + WCH SDK и проверены
на Raspberry Pi: HID (`tests/hardware/wch32v307/hid`, `1209:0004`,
`WCH32V307-HID`) — `hidraw`, feature GET/SET и эхо OUT→IN; MSC
(`tests/hardware/wch32v307/msc`, `1209:0005`, `WCH32V307-MSC`) —
`usb-storage`, RAM-диск 16×512; MIDI (`tests/hardware/wch32v307/midi`,
`1209:0006`, `WCH32V307-MIDI`) — `snd-usb-audio`, `amidi`, эхо событий;
AVRISP (`tests/hardware/wch32v307/avrisp`, `1209:0007`,
`WCH32V307-AVRISP`) — `pyusb` V2-тест с эмулятором AVR-таргета. Подробности —
в [docs/functions/hid.md](docs/functions/hid.md),
[docs/functions/msc.md](docs/functions/msc.md),
[docs/functions/midi.md](docs/functions/midi.md),
[docs/functions/avrisp.md](docs/functions/avrisp.md).

### AVR (ATmega32U4, Arduino Pro Micro 16 МГц)

Сборка без Arduino core (его USB ISR конфликтуют с бэкендом), CMake +
`avr-gcc` из PlatformIO (`toolchain-atmelavr/bin`):

```sh
cmake -S tests/hardware/avr/cdc_acm -B build-avr-cdc -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/tests/hardware/avr/cmake/avr-gcc.cmake \
  -DAVR_GCC_DIR=$HOME/.platformio/packages/toolchain-atmelavr/bin
cmake --build build-avr-cdc
```

Прошивка через штатный USB-загрузчик Caterina (отдельный отладчик/ISP не
нужен): `tests/hardware/avr/upload.py` делает 1200 bps touch CDC-прошивки
(или шлёт vendor-запрос `0x0A` conformance-прошивке), находит порт
загрузчика и запускает `avrdude -c avr109`:

```sh
python tests/hardware/avr/upload.py \
  --hex "%LOCALAPPDATA%/Temp/nyausb-avr-cdc-build/nyausb_atmega32u4_cdc_acm.hex"
python tools/host/cdc_echo.py --vid 0x1209 --pid 0x0001
```

Conformance-прошивка (`tests/hardware/avr/conformance`, `1209:0002`,
`ATMEGA32U4-CONF`) проходит `tools/host/conformance_usb.py` 9/9. Для строк
используется `nyausb_rom_progmem()` (чтение flash через `pgm_read_byte`).
Для conformance-прошивки на ATmega32U4 RAM плотная (~1.9 КБ из 2.5 КБ),
поэтому в `CMakeLists.txt` уменьшены лимиты ядра (`CONFIG_DESC_MAX=64` и др.);
для CDC-прошивки используется ~1.1 КБ RAM.
Вход в загрузчик доступен также через необязательный
`nyausb_atmega32u4_arm_bootloader_reset()` из callback-а CDC.

Донглы новых функций (`tests/hardware/avr/{hid,msc,midi,avrisp}`,
`1209:0004`..`1209:0007`, serial `ATmega32U4-*`) собраны под ограничения
ATmega32U4 (2.5 КБ RAM / 28 КБ flash): 2 эндпоинта
(`NYAUSB_AVR_USB_MAX_EPS=2`), очередь событий 8, строки и дескрипторы в
PROGMEM; HID-буферы 8 Б, MSC — 16×512 с детерминированным паттерном и кэшем
одного сектора, AVRISP — эмулятор flash 64 Б / EEPROM 8 Б. Занятая RAM:
HID 677 Б, MSC 1309 Б, MIDI 902 Б, AVRISP 1344 Б. Все четыре проверены:
HID — Windows `hid_smoke.py` и RPi `hidraw`; MSC/MIDI/AVRISP — на RPi
(`usb-storage` `/dev/sda`, `amidi`, `pyusb` V2-тест). Для AVR MSC Linux
пишет 4-КиБ страницу (8 секторов), поэтому проверка записи/чтения идёт по
последнему сектору страницы (15 и 7). Прошивка через Caterina: для
CDC/conformance работает 1200 bps touch (`upload.py`), но после заливки
HID/MSC/MIDI/AVRISP нужен **двойной быстрый сброс** (RESET дважды или
RST→GND дважды), иначе Pro Micro сразу запускает приложение; `avrdude
-c avr109 -p atmega32u4 -P /dev/ttyACM0 -b 57600 -D -U flash:w:<hex>:i`
установлен и на RPi (7.1).

Подробности по бэкендам, раскладке FIFO и ограничениям — в
[docs/porting.md](docs/porting.md).

Планируемые каталоги:

```text
src/functions/       cdc_acm, hid, msc, midi, avrisp, audio, net, vendor, ...
src/services/        переносимые протоколы поверх USB (scsi, ...)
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

1. Матрица HID, MSC, MIDI и AVRISP на доступных платах закрыта: CH32V307,
   ESP32-S3, STM32F4, STM32F1 и AVR (ATmega32U4) — все четыре проверены на
   Raspberry Pi (HID на ESP32-S3 также Windows HID API, MIDI на ESP32-S3 —
   Windows `winmm`, HID на AVR — Windows HID API). (RNDIS, CDC-NCM и
   CDC-ECM проверены: ESP32-S3 — Wi-Fi STA + NAPT, DHCP/ICMP/DNS/HTTP;
   CH32V307 — встроенный 10M Ethernet PHY; NCM — UsbNcm Host Device, DHCP
   от LAN, 1 МБ ~496 КБ/с; ECM — Raspberry Pi OS `cdc_ether`, DHCP,
   ping/DNS/HTTPS, 1 МБ ~234 КБ/с.)
2. ESP32-S2 проверен на LOLIN S2 Mini (`lolin_s2_mini`): conformance
   `tests/hardware/esp32s2/conformance` — 9/9 (`conformance_usb.py`) и CDC
   `tests/hardware/esp32s2/cdc_acm` — 4/4 (`cdc_echo.py`, 13/64/100/300 Б).
   ESP32-C3/C6 не имеют USB OTG (только USB-Serial/JTAG) и для nyausb не
   подходят.
3. Расширение матрицы плат и контроллеров (STM32F303/F401/F407,
   AT32F403A, CY7C68013A, GR-SAKURA и др.).
4. Убрать workaround `HAL_Delay(1)` в STM32F4 MSC: найти корректное
   исправление первопричины в DWC2/STM32F4-бэкенде (с проверкой на STM32F4
   и ESP32-S3).
