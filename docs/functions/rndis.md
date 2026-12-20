# RNDIS

Функция `nyausb::rndis` реализует Remote NDIS over USB (RNDIS 1.0) — сетевой
интерфейс, который Windows видит как обычный Ethernet-адаптер без
дополнительного INF-драйвера. Исходник: `src/functions/rndis/rndis.c`,
публичный API — `include/nyausb/rndis.h`.

Функция переносимая: использует только API ядра, не зависит от контроллера и
платформы и не выделяет динамическую память. Обмен Ethernet-кадрами с
приложением (Wi-Fi/lwIP на ESP32-S3, Ethernet MAC/PHY на CH32V307)
выполняется через callback и `nyausb_rndis_send()`.

## Интерфейсы и эндпоинты

| Элемент | Значение |
|---|---|
| IAD | class `0x02`, subclass `0x02`, protocol `0xFF` |
| Communication interface | class `0x02` (CDC Control), subclass `0x02`, protocol `0xFF` |
| Functional descriptors | Header, Call Management, ACM, Union (как у CDC-ACM) |
| Interrupt IN | 8 байт, `bInterval` = 9 мс (настраивается) |
| Data interface | class `0x0A` (CDC Data), subclass/protocol `0` |
| Bulk IN / Bulk OUT | 64 байта каждый |

Для устройства обычно задают `device_class = 0xEF`,
`device_subclass = 0x02`, `device_protocol = 0x01` в
`nyausb_device_config_t`.

## Конфигурация и колбэки

```c
typedef struct nyausb_rndis_config {
    uint8_t mac[6];             /* MAC-адрес Ethernet-интерфейса */
    nyausb_rom_t interface_string;
    uint8_t notify_interval;    /* 0 -> 9 мс */
    uint32_t max_transfer_size; /* 0 -> NYAUSB_RNDIS_BUFFER_SIZE */
} nyausb_rndis_config_t;

typedef struct nyausb_rndis_callbacks {
    void (*frame_rx)(nyausb_rndis_t *rndis, void *user,
                     const uint8_t *frame, uint16_t len);
} nyausb_rndis_callbacks_t;
```

- `frame_rx` вызывается для каждого Ethernet-кадра (без RNDIS-заголовка),
  принятого от хоста по bulk OUT;
- `link_up` (поле `nyausb_rndis_t`) — состояние линка для
  `OID_GEN_MEDIA_CONNECT_STATUS` (`1` = connected, `0` = disconnected);
- `nyausb_rndis_send(rndis, frame, len)` — отправить Ethernet-кадр (14..1514
  байт) хосту; функция сама формирует `REMOTE_NDIS_PACKET_MSG`, дробит на
  64-байтные пакеты и добавляет ZLP при необходимости. Если предыдущий кадр
  ещё отправляется, возвращает `NYAUSB_ERR_BUSY`.

Размеры буферов задаются в `include/nyausb/config.h`:
`NYAUSB_RNDIS_FRAME_MAX` (1514), `NYAUSB_RNDIS_BUFFER_SIZE` (1600),
`NYAUSB_RNDIS_CTRL_BUFFER_SIZE` (512).

## Управляющий канал

RNDIS-команды передаются через CDC class-запросы к Communication interface:

- `SEND_ENCAPSULATED_COMMAND` (`bRequest = 0x00`, host → device, EP0 OUT);
- `GET_ENCAPSULATED_RESPONSE` (`bRequest = 0x01`, device → host, EP0 IN).

После обработки команды функция готовит ответ, выставляет
`RESPONSE_AVAILABLE` (8 байт: type `0`, length `8`) на interrupt IN и отдаёт
ответ по `GET_ENCAPSULATED_RESPONSE`.

Поддерживаемые сообщения:

- `REMOTE_NDIS_INITIALIZE_MSG` → `INITIALIZE_CMPLT` (802.3, connectionless,
  `MaxTransferSize` из конфигурации);
- `REMOTE_NDIS_HALT_MSG` (без ответа, сбрасывает packet filter);
- `REMOTE_NDIS_QUERY_MSG` → `QUERY_CMPLT`:
  - `OID_GEN_SUPPORTED_LIST`, `HARDWARE_STATUS`, `MEDIA_SUPPORTED`,
    `MEDIA_IN_USE`, `MAXIMUM_LOOKAHEAD`, `CURRENT_LOOKAHEAD`,
    `MAXIMUM_FRAME_SIZE`, `LINK_SPEED` (100 Мбит/с),
    `TRANSMIT_BLOCK_SIZE`, `RECEIVE_BLOCK_SIZE`, `VENDOR_ID`,
    `VENDOR_DESCRIPTION` (`"nyausb RNDIS"`), `VENDOR_DRIVER_VERSION`,
    `DRIVER_VERSION`, `CURRENT_PACKET_FILTER`, `MAXIMUM_TOTAL_SIZE`,
    `MAC_OPTIONS`, `MEDIA_CONNECT_STATUS`, `PHYSICAL_MEDIUM`;
  - `OID_802_3_PERMANENT_ADDRESS`, `OID_802_3_CURRENT_ADDRESS`;
  - `OID_802_3_MULTICAST_LIST` (пустой), `OID_802_3_MAXIMUM_LIST_SIZE` (32),
    `OID_802_3_MAC_OPTIONS`;
  - для неизвестных OID — `RNDIS_STATUS_NOT_SUPPORTED` (`0xC00000BB`);
- `REMOTE_NDIS_SET_MSG` → `SET_CMPLT` (сохраняется
  `OID_GEN_CURRENT_PACKET_FILTER`);
- `REMOTE_NDIS_RESET_MSG` → `RESET_CMPLT` (сбрасывает packet filter);
- `REMOTE_NDIS_KEEPALIVE_MSG` → `KEEPALIVE_CMPLT`.

## Передача данных

- **Host → device:** функция принимает bulk OUT пакеты по 64 байта,
  собирает `REMOTE_NDIS_PACKET_MSG` (заголовок 44 байта + Ethernet-кадр),
  проверяет `DataOffset`/`DataLength` и вызывает `frame_rx`.
- **Device → host:** `nyausb_rndis_send()` формирует заголовок
  `REMOTE_NDIS_PACKET_MSG` (`MessageType=1`, `DataOffset=44`,
  `DataLength=len`), отправляет данные bulk IN пакетами и завершающий ZLP,
  если длина кратна 64.

## Host-тесты

`tests/host/test_rndis.c`, цель `nyausb.rndis`:

- `test_descriptors` — configuration descriptor (75 байт): IAD, CDC
  functional descriptors, interrupt IN 8 байт / 9 мс, data interface,
  bulk IN/OUT 64, адреса эндпоинтов;
- `test_rndis_control` — INITIALIZE + notification + GET_ENCAPSULATED_RESPONSE,
  QUERY MAC/link status/packet filter/неизвестный OID/vendor description,
  SET packet filter, KEEPALIVE, RESET, HALT;
- `test_rndis_bulk` — отправка кадров 60 и 20 байт (64+40 и 64+ZLP),
  BUSY при повторной отправке, приём кадров 60 и 20 байт (включая ZLP),
  повторное взведение bulk OUT.

## Microsoft OS Descriptors и проверка на Windows

Для привязки RNDIS-драйвера Windows (`usbrndis6`) функция предоставляет
Microsoft OS 1.0 дескрипторы (через опциональные `os_vendor_code`,
`get_os_string`, `os_control` в контракте функции):

- string descriptor с индексом `0xEE`: `MSFT100` + vendor code `0x01`;
- Extended Compatible ID (device recipient, `wIndex=4`):
  `CompatibleID = "RNDIS"`, `SubCompatibleID = "5162001"`;
- Extended Properties (interface recipient, `wIndex=5`): пустой список.

Особенности протокола, проверенные на Windows:

- `RESPONSE_AVAILABLE` notification (interrupt IN) — 8 байт `{ 1, 0 }`;
- `InformationBufferOffset` в `QUERY_CMPLT`/`SET_MSG` и `DataOffset` в
  `REMOTE_NDIS_PACKET_MSG` отсчитываются от байта 8 (после
  `MessageType`/`MessageLength`), а не от начала сообщения;
- `QUERY_CMPLT` — заголовок 24 байта (без `DeviceVcHandle`);
- `RESET_CMPLT` — 16 байт, `AddressingReset = 1`.

## Прошивка NAT-роутера ESP32-S3

Прошивка `tests/hardware/esp32s3/rndis` (`1209:000C`) — RNDIS-адаптер с
выходом в интернет через Wi-Fi STA и NAPT:

- кастомный `esp_netif` со стеком `ESP_NETIF_NETSTACK_DEFAULT_ETH`,
  DHCP-сервером `192.168.4.1/24` и MAC `02:12:09:00:0B:01`;
- Wi-Fi STA (`CONFIG_NYAUSB_WIFI_SSID` / `CONFIG_NYAUSB_WIFI_PASSWORD`
  задаются через menuconfig, раздел «nyausb RNDIS demo», или локальный
  `sdkconfig.esp32s3`; в репозитории секретов нет), переподключение при
  `WIFI_EVENT_STA_DISCONNECTED`, `WIFI_PS_NONE`;
- в `sdkconfig.defaults` включены `CONFIG_LWIP_IP_FORWARD=y` и
  `CONFIG_LWIP_IPV4_NAPT=y`; NAPT включается на RNDIS-netif по
  `IP_EVENT_STA_GOT_IP` (`esp_netif_napt_enable`) и выключается по
  `IP_EVENT_STA_LOST_IP`;
- DNS для DHCP-клиентов RNDIS: DHPCPS-сервер ESP-IDF по умолчанию отдаёт
  свой адрес (`192.168.4.1`), а lwIP не имеет DNS-прокси. Прошивка до старта
  DHCP-сервера включает опцию `ESP_NETIF_DOMAIN_NAME_SERVER` и задаёт
  fallback `8.8.8.8` (работает через NAPT до подключения Wi-Fi), а после
  `STA_GOT_IP` обновляет DNS адресом upstream-сервера из STA
  (`esp_netif_get_dns_info` → `esp_netif_set_dns_info`). Опцию DHCP-сервера
  можно менять только до запуска (`esp_netif_action_start` запускает DHCPS
  сам, иначе `ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED`);
- `link_up` всегда равен 1: виртуальный Ethernet-линк RNDIS поднят, пока
  USB сконфигурирован. Если отдавать 0 до подключения Wi-Fi, Windows
  помечает адаптер как media-disconnected и не восстанавливает его при
  последующем подключении Wi-Fi;
- исходящие кадры от lwIP буферизуются в очереди (`RNDIS_TX_QUEUE_LEN=32`)
  и выкачиваются из `usb_task` в `nyausb_rndis_send()` по мере освобождения
  единственного TX-буфера; статистика `tx/tx_drop/rx/rx_drop` печатается
  раз в 5 с.

Прошивка собирается через PlatformIO (`pio run -e esp32s3`,
`pio run -e esp32s3 -t upload`). На плате с CH343 `pio upload` на скорости
по умолчанию иногда падает после «Running stub...» с
`Invalid head of packet`: помогает `upload_speed = 115200` или прямая
заливка `esptool.py -p COM45 -b 115200 write_flash ...` из
`.pio/build/esp32s3`. Открытие COM45 через pyserial с активными DTR/RTS
сбрасывает плату (auto-reset CH343); читать лог без сброса можно с
`dtr=False, rts=False`.

Проверено на Windows (хост подключён к той же Wi-Fi-сети, что и ESP32-S3):

- адаптер «Remote NDIS Compatible Device» получает по DHCP `192.168.4.2/24`,
  шлюз `192.168.4.1`, DNS — fallback `8.8.8.8` либо upstream DNS Wi-Fi
  (в зависимости от того, успел ли ESP32-S3 подключиться к Wi-Fi до
  DHCP-запроса; оба варианта рабочие);
- `ping 192.168.4.1` — OK; `ping 8.8.8.8`, `ping 1.1.1.1`, DNS-запрос к
  `8.8.8.8`, HTTP и HTTPS через временный маршрут через `192.168.4.1`
  (ICMP, UDP/53, TCP) — OK;
- загрузка 1 МБ с `speed.cloudflare.com` через NAPT: HTTP 200, ~40–55 КБ/с
  (ожидаемо для full-speed bulk 64 байта на пакет), ~5–6 % `tx_drop`
  (переполнение очереди при всплеске, TCP ретранслирует);
- `rx_drop = 0`, Wi-Fi-соединение и NAPT стабильны.

Дальнейшие шаги: RNDIS на CH32V307 Evaluation Board (Ethernet MAC/PHY),
затем CDC-ECM.
