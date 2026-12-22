# CDC-ECM

Функция `nyausb::ecm` реализует USB CDC-ECM (Ethernet Control Model) —
сетевой интерфейс, который Linux (драйвер `cdc_ether`), macOS, Android и
другие ОС с класс-драйвером ECM видят как обычный Ethernet-адаптер.
Исходник: `src/functions/ecm/ecm.c`, публичный API — `include/nyausb/ecm.h`.
В Windows 10/11 штатного драйвера CDC-ECM нет (поддерживаются RNDIS и
CDC-NCM); для Windows используйте `nyausb::rndis` или `nyausb::ncm`.

Функция переносимая: использует только API ядра, не выделяет динамическую
память; обмен Ethernet-кадрами с приложением идёт через callback `frame_rx`
и `nyausb_ecm_send()`.

## Конфигурация и API

```c
typedef struct nyausb_ecm_config {
    uint8_t mac[6];             /* MAC-адрес Ethernet-интерфейса */
    nyausb_rom_t interface_string;
    uint8_t notify_interval;    /* bInterval interrupt IN, 0 -> 32 мс */
    uint32_t link_bitrate;      /* CONNECTION_SPEED_CHANGE, 0 -> 100 Мбит/с */
} nyausb_ecm_config_t;

typedef struct nyausb_ecm_callbacks {
    void (*frame_rx)(nyausb_ecm_t *ecm, void *user,
                     const uint8_t *frame, uint16_t len);
} nyausb_ecm_callbacks_t;
```

`config` и `callbacks` передаются в `nyausb_ecm_init(ecm, user, &cfg, &cb)` и
копируются в объект; `frame_rx` задаётся в `cb` до инициализации.

- `frame_rx` вызывается для каждого Ethernet-кадра (без FCS), принятого от
  хоста по bulk OUT (один кадр на USB-трансфер);
- `nyausb_ecm_send(ecm, frame, len)` — отправить Ethernet-кадр (14..1514
  байт) хосту одним bulk IN трансфером; при занятом TX-буфере возвращает
  `NYAUSB_ERR_BUSY`; если data-интерфейс не в alternate setting 1 —
  `NYAUSB_ERR_STATE`;
- `nyausb_ecm_set_link(ecm, up)` — обновить состояние линка и отправить
  уведомление `NETWORK_CONNECTION`;
- `nyausb_ecm_is_configured()`, `nyausb_ecm_tx_busy()`.

Буферы: `NYAUSB_ECM_FRAME_MAX` (1514), `NYAUSB_ECM_NOTIFY_SIZE` (16) в
`include/nyausb/config.h`.

## Дескрипторы и интерфейсы

| Элемент | Значение |
|---|---|
| IAD | class `0x02`, subclass `0x06` (ECM), protocol `0x00` |
| Communication interface | class `0x02`, subclass `0x06`, protocol `0x00` |
| Functional descriptors | Header (`bcdCDC = 0x0110`), Union, Ethernet Networking (13 байт: `iMACAddress` = строка из 12 hex-цифр MAC, statistics 0, `wMaxSegmentSize = 1514`, MC filters 0, power filters 0) |
| Interrupt IN notification | 16 байт, `bInterval` = 32 мс (настраивается) |
| Data interface alt 0 | class `0x0A`, subclass `0x00`, protocol `0x00`, без эндпоинтов |
| Data interface alt 1 | class `0x0A`, subclass `0x00`, protocol `0x00`, bulk IN/OUT по 64 байта |

Полный конфигурационный дескриптор — 88 байт. Строка MAC-адреса
формируется автоматически из `config.mac` в верхнем регистре
(`"021209000B06"`).

## Управляющие запросы и уведомления

Class-запросы к Communication interface (`bmRequestType = 0xA1/0x21`,
`wIndex = comm_interface`):

- `SET_ETHERNET_PACKET_FILTER (0x43)` (OUT, `wLength=0`) — сохраняет
  `wValue` в `packet_filter`; если data-интерфейс активен (alt 1) и линк
  поднят, ставит в очередь `NETWORK_CONNECTION` (up);
- остальные запросы (включая `SEND_ENCAPSULATED_COMMAND`/`GET_ENCAPSULATED_RESPONSE`
  и `SET_ETHERNET_MULTICAST_FILTERS`) отклоняются STALL.

Уведомления на interrupt IN (`bmRequestType = 0xA1`, `wIndex = comm_interface`):

- `CONNECTION_SPEED_CHANGE` (`bRequest = 0x2A`, 16 байт: header 8 +
  downlink/uplink u32 = `link_bitrate`);
- `NETWORK_CONNECTION` (`bRequest = 0x00`, 8 байт, `wValue = link_up ? 1 : 0`,
  `wLength = 0`).

При переходе data-интерфейса в alternate setting 1 функция взводит приём
на bulk OUT и ставит в очередь оба уведомления (скорость, затем
`NETWORK_CONNECTION`). `nyausb_ecm_set_link()` отправляет
`NETWORK_CONNECTION` при изменении линка.

## Передача данных

- **Host → device:** `nyausb_ep_read` до `NYAUSB_ECM_FRAME_MAX` байт; кадры
  длиной 14..1514 передаются в `frame_rx`, ZLP и короткие (<14) кадры
  игнорируются; после обработки приём взводится снова.
- **Device → host:** `nyausb_ecm_send()` копирует кадр во внутренний
  `tx_buf` (до 1514 байт) и отправляет одним bulk IN трансфером; если длина
  кратна 64, после завершения данных отправляется ZLP. `tx_busy`
  удерживается до завершения данных и ZLP.
- WCH USBFS backend поддерживает whole-transfer IN/OUT (см.
  `docs/architecture.md`), поэтому передача кадров до 1514 байт работает
  на CH32V307 без ручной нарезки в функции.

## Host-тесты

`tests/host/test_ecm.c`, цель `nyausb.ecm` (3 сценария):

- `test_descriptors` — конфигурация 88 байт (IAD, functional descriptors,
  alt0/alt1, bulk 64), MAC-строка UTF-16, enumerate, alt0/alt1, alt2→STALL,
  `GET_INTERFACE`, уведомления speed+link, `set_link`, повторный alt1;
- `test_control` — `SET_ETHERNET_PACKET_FILTER` до/после alt1, link down/up,
  неверные направления/интерфейсы/неподдерживаемые запросы → STALL;
- `test_bulk` — TX 60/64 байт (+ZLP), BUSY, невалидные длины; RX 60 байт,
  игнор ZLP/runt, кадр 1514 байт, halt/clear halt bulk OUT, alt0.

## Hardware: CH32V307 ECM-донгл

`tests/hardware/wch32v307/ecm` (`1209:000E`, `bcdDevice = 0x0100`, serial
`WCH32V307-ECM`, MAC `02:12:09:00:0B:06`, `link_bitrate = 10 Мбит/с`) —
CDC-ECM-донгл на встроенном 10BASE-T PHY CH32V307 (`eth10.c/h` — polled
PLL3 60 МГц, DMA-дескрипторы, обход инверсной полярности PN). `frame_rx` →
`eth10_tx()`, принятые из Ethernet кадры через pending-буфер уходят в
`nyausb_ecm_send()`, при смене линка вызывается `nyausb_ecm_set_link()`.
Сборка: CMake + WCH SDK (`CH32V307VCT.zip`), прошивка MounRiver OpenOCD
`wch-riscv.cfg`; размер: text 16976, data 64, bss 23928.

Проверено на **Raspberry Pi (Raspberry Pi OS, kernel 6.18, aarch64)**
при подключении CH32V307 напрямую в USB-порт:

- `dmesg`: `idVendor=1209, idProduct=000e`, `Product: nyausb ECM`,
  `SerialNumber: WCH32V307-ECM`; `cdc_ether` создаёт `usb0` с MAC
  `02:12:09:00:0b:06`;
- линк поднят (`carrier=1`, `UP,LOWER_UP`); **DHCP от LAN-роутера получен
  автоматически**: `usb0` — `192.168.1.224/24`, default route via
  `192.168.1.1` dev usb0 (metric 101);
- `ping -I usb0 192.168.1.1` — 3/3 (1.6–2.4 мс); `ping -I usb0 8.8.8.8` —
  3/3 (~40 мс, TTL 112); DNS (`ya.ru`) и `curl --interface usb0
  https://example.com/` — HTTP 200; загрузка 1 МБ с `speed.cloudflare.com`
  через usb0 — HTTP 200, ~234 КБ/с (4.3 с);
- `ip -s link show usb0`: ошибок нет, TX dropped 0; после загрузки
  RX ~9.5 МБ / 15 043 пакета, TX ~64.6 КБ / 712 пакетов.

### Замечание про Windows/VMware

На Windows 10 адаптер ECM не устанавливается (нет штатного драйвера). При
попытке проброса устройства в Ubuntu-виртуалку через VMware Workstation 16
Player подключение не удалось: на хосте присутствовал сторонний INF
`oem288.inf` (libwdi «CP2102N USB to UART Bridge Controller»), который
матчил `USB\VID_0E0F&PID_0001` (прокси-идентификатор VMware USB Device) и
вешал `usbser` с ошибкой `CM_PROB_FAILED_START`, из-за чего VMware получал
«Driver error». Проверка была выполнена на Raspberry Pi без VMware.
