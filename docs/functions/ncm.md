# CDC-NCM

Функция `nyausb::ncm` реализует USB CDC-NCM (Network Control Model) — сетевой
интерфейс, который Windows 10/11, Linux и macOS видят как Ethernet-адаптер.
Исходник: `src/functions/ncm/ncm.c`, публичный API — `include/nyausb/ncm.h`.

В отличие от CDC-ECM, в Windows 10 есть штатный драйвер CDC-NCM
(`UsbNcm.sys`, `usbncm.inf`), поэтому NCM проверяется на Windows без
сторонних драйверов. Функция переносимая: использует только API ядра, не
выделяет динамическую память; обмен Ethernet-кадрами с приложением идёт через
callback `frame_rx` и `nyausb_ncm_send()`.

## Конфигурация и API

```c
typedef struct nyausb_ncm_config {
    uint8_t mac[6];             /* MAC-адрес Ethernet-интерфейса */
    nyausb_rom_t interface_string;
    uint8_t notify_interval;    /* bInterval interrupt IN, 0 -> 32 мс */
    uint16_t max_datagrams;     /* датаграмм в NTB, 0 -> 6 (1..15) */
    uint32_t link_bitrate;      /* CONNECTION_SPEED_CHANGE, 0 -> 100 Мбит/с */
} nyausb_ncm_config_t;

typedef struct nyausb_ncm_callbacks {
    void (*frame_rx)(nyausb_ncm_t *ncm, void *user,
                     const uint8_t *frame, uint16_t len);
} nyausb_ncm_callbacks_t;
```

`config` и `callbacks` передаются в `nyausb_ncm_init(ncm, user, &cfg, &cb)` и
копируются в объект; `frame_rx` задаётся в `cb` до инициализации.

- `frame_rx` вызывается для каждого Ethernet-кадра (без FCS), извлечённого из
  NTB16, принятого от хоста по bulk OUT;
- `nyausb_ncm_send(ncm, frame, len)` — отправить Ethernet-кадр (14..1514
  байт) хосту в NTB16; при занятом TX-буфере возвращает `NYAUSB_ERR_BUSY`;
  если data-интерфейс не в alternate setting 1 — `NYAUSB_ERR_STATE`;
- `nyausb_ncm_set_link(ncm, up)` — обновить состояние линка и отправить
  уведомление `NETWORK_CONNECTION` (если интерфейс активен);
- `nyausb_ncm_is_configured()`, `nyausb_ncm_tx_busy()`.

Буферы задаются в `include/nyausb/config.h`: `NYAUSB_NCM_FRAME_MAX` (1514),
`NYAUSB_NCM_IN_NTB_MAX` / `NYAUSB_NCM_OUT_NTB_MAX` (2048),
`NYAUSB_NCM_CTRL_BUFFER_SIZE` (32), `NYAUSB_NCM_REPLY_SIZE` (28),
`NYAUSB_NCM_NOTIFY_SIZE` (16), `NYAUSB_NCM_MAX_DATAGRAMS` (15).

## Дескрипторы и интерфейсы

| Элемент | Значение |
|---|---|
| IAD | class `0x02`, subclass `0x0D` (NCM), protocol `0x00` |
| Communication interface | class `0x02`, subclass `0x0D`, protocol `0x00` |
| Functional descriptors | Header (`bcdCDC = 0x0110`), Union, Ethernet Networking (13 байт, `iMACAddress` = строка MAC), NCM (6 байт, `bcdNcmVersion = 0x0100`, `bmNetworkCapabilities = 0x21`: ETH_FILTER + NTB_INPUT_SIZE) |
| Interrupt IN notification | 16 байт, `bInterval` = 32 мс (настраивается) |
| Data interface alt 0 | class `0x0A`, subclass `0x00`, protocol `0x01`, без эндпоинтов |
| Data interface alt 1 | class `0x0A`, subclass `0x00`, protocol `0x01`, bulk IN/OUT по 64 байта |

Строка `iMACAddress` формируется автоматически из `config.mac` как 12
hex-цифр в верхнем регистре (`"021209000B05"`). Полный конфигурационный
дескриптор — 94 байта.

**Microsoft OS 1.0 Descriptors.** `usbncm.inf` в Windows сопоставляет драйвер
только с `USB\MS_COMP_WINNCM` (строка для generic `Class_02&SubClass_0d&Prot_00`
в INF закомментирована), поэтому функция предоставляет MS OS 1.0 дескрипторы
через `os_vendor_code = 0x01`:

- строка с индексом `0xEE`: `MSFT100` + vendor code `0x01`;
- Extended Compatible ID (device recipient, `wIndex = 4`): 40 байт,
  `bFirstInterfaceNumber = comm_interface`, `bReserved1 = 0x01`,
  `CompatibleID = "WINNCM"`, `SubCompatibleID = 0`;
- Extended Properties (interface recipient, `wIndex = 5`): пустой список.

Windows кэширует наличие OS vendor code в реестре
`HKLM\SYSTEM\CurrentControlSet\Control\usbflags\<VID><PID><REV>` (`osvc=1 1`
или `osvc=0 0`). Если устройство хотя бы раз перечислялось **без** MS OS
дескрипторов, для этой ревизии (`bcdDevice`) останется `osvc=0`, и Windows не
станет запрашивать `WINNCM`. Поэтому для NCM-прошивки CH32V307 используется
`bcdDevice = 0x0101`; при изменении MS OS дескрипторов ревизию нужно поднимать.

## Управляющие запросы

Class-запросы к Communication interface (`bmRequestType = 0xA1/0x21`,
`wIndex = comm_interface`):

| Запрос | Код | Ответ |
|---|---|---|
| `GET_NTB_PARAMETERS` | `0x80` (IN) | 28 байт: `wLength=28`, форматы NTB16 (`0x0001`), `dwNtbInMaxSize`/`dwNtbOutMaxSize`, NDP divisor 4, remainder 2 (IN) / 0 (OUT), alignment 4, `wNtbOutMaxDatagrams = max_datagrams` |
| `GET_NTB_INPUT_SIZE` | `0x85` (IN) | 4 байта `dwNtbInMaxSize` (при `wLength >= 8` — 8 байт: размер + `wNtbInMaxDatagrams` + reserved) |
| `SET_NTB_INPUT_SIZE` | `0x86` (OUT) | 4 или 8 байт; размер 2048..65535, ограничивается `NYAUSB_NCM_IN_NTB_MAX`; датаграммы клампятся к `max_datagrams` (0/wLength=4 -> default) |
| `SET_ETHERNET_PACKET_FILTER` | `0x43` (OUT, `wLength=0`) | сохраняет `wValue` в `packet_filter` |

Остальные запросы (включая encapsulated commands) отклоняются STALL.

## Уведомления (interrupt IN)

При переходе data-интерфейса в alternate setting 1 функция ставит в очередь:

1. `CONNECTION_SPEED_CHANGE` (16 байт): `bmRequestType=0xA1`,
   `bRequest=0x2A`, `wIndex=comm_interface`, `wLength=8`, затем
   `downlink`/`uplink` = `link_bitrate` (младшие/старшие 32 бита);
2. `NETWORK_CONNECTION` (8 байт): `bmRequestType=0xA1`, `bRequest=0x00`,
   `wValue = link_up ? 1 : 0`, `wIndex=comm_interface`, `wLength=0`.

`nyausb_ncm_set_link()` отправляет `NETWORK_CONNECTION` при изменении линка.

## Передача данных (NTB16)

Используется только 16-битный NTB (NTB16), без CRC:

- **Host -> device (bulk OUT):** функция принимает один NTB16 в `rx_buf`
  (запрос `nyausb_ep_read` длиной до `NYAUSB_NCM_OUT_NTB_MAX`), проверяет
  `NTH16` (`"NCMH"`, `wHeaderLength=12`, `wBlockLength`),
  `NDP16` (`"NCM0"`/`"NCM1"`, `wNextNdpIndex=0`, `wLength >= 16`, границы),
  терминирующую запись, все `dpe16` (в пределах NTB, не пересекают NTH/NDP,
  длина 14..1514) и выдаёт все датаграммы в `frame_rx`. `wBlockLength = 0`
  означает использование длины фактического трансфера; ZLP игнорируется;
  некорректные NTB отбрасываются (`rx_ntb_errors`).
- **Device -> host (bulk IN):** `nyausb_ncm_send()` собирает NTB16 из одной
  датаграммы: `NTH16` (12 байт), `NDP16` (8 байт, `wLength=16`: одна запись +
  терминатор), данные с offset 28 с выравниванием до 4 байт нулями,
  `wSequence` инкрементируется; при длине, кратной 64, после завершения
  данных отправляется ZLP. Если NTB не влезает в `xmit_max_ntb_size`,
  возвращается `NYAUSB_ERR_INVALID`.

### Особенность бэкенда WCH USBFS

`port/controller/wch_usbfs` изначально поддерживал только один пакет
max_packet на IN-транзакцию и отклонял `ep_start_xfer` с `len > max_packet`
(`NYAUSB_ERR_UNSUPPORTED`), поэтому NTB16 длиннее 64 байт не отправлялись
(сообщения Windows не принимал, DHCP не работал). Бэкенд дополнен поддержкой
whole-transfer IN: `op_ep_start_xfer` сохраняет указатель/длину буфера,
первые и последующие порции до `max_packet` копируются в SRAM-буфер
эндпоинта по мере завершения пакетов (с корректным toggle), завершение
трансфера и ZLP-флаг (`NYAUSB_XFER_ZLP`) обрабатываются в `pump_endpoints`.
Это делает поведение WCH USBFS таким же, как у mock/DWC2, и позволяет
передавать произвольные IN-трансферы (NTB16, большие ответы и т.п.).

## Host-тесты

`tests/host/test_ncm.c`, цель `nyausb.ncm`: дескрипторы конфигурации (94
байта, IAD/functional/alt0/alt1/endpoint'ы), MAC-строка, MS OS 1.0
дескрипторы (`MSFT100`, `WINNCM`, properties), `SET_INTERFACE` alt0/alt1/alt2,
уведомления SPEED_CHANGE + NETWORK_CONNECTION и `set_link`, все class-запросы
(включая граничные значения `SET_NTB_INPUT_SIZE`, неверные направления и
интерфейсы), TX NTB16 (60/36/61 байт: ZLP, выравнивание, sequence, BUSY),
RX NTB16 (2 датаграммы, `NCM0`/`NCM1`, `wBlockLength=0`, ZLP, ошибки подписи/
длины/терминатора/перекрытия/runt), halt/clear halt bulk OUT.

## Прошивка CH32V307 (USB-Ethernet донгл NCM)

`tests/hardware/wch32v307/ncm` (`1209:000D`, `bcdDevice = 0x0101`, serial
`WCH32V307-NCM`, MAC `02:12:09:00:0B:05`, `link_bitrate = 10 Мбит/с`) —
NCM-донгл на встроенном 10BASE-T PHY CH32V307 (драйвер `eth10.c/h` взят из
RNDIS-прошивки: PLL3 60 МГц, polled MAC/DMA, обход инверсной полярности PN).
`frame_rx` передаёт кадр в `eth10_tx()`, принятые из Ethernet кадры через
pending-буфер уходят в `nyausb_ncm_send()`; при смене линка вызывается
`nyausb_ncm_set_link()`. Сборка — CMake + WCH SDK (`CH32V307VCT.zip`),
прошивка — MounRiver OpenOCD `wch-riscv.cfg`.

Проверено на Windows 10 Pro 20H2 (драйвер `UsbNcm.sys` установился
автоматически как «UsbNcm Host Device», адаптер `Ethernet 11`):

- DHCP от LAN-роутера: `192.168.1.223/24`, шлюз/DNS `192.168.1.1`;
- `ping 192.168.1.1` и `ping 8.8.8.8` — 2/2 без потерь, `Resolve-DnsName
  ya.ru` (A/AAAA), `https://example.com/` — 200, загрузка 1 МБ с
  `speed.cloudflare.com` через адаптер — ~496 КБ/с (2.0 с);
- события NDIS reset (Id 10400) отсутствуют; счётчики адаптера растут.
- **Отладка:** не увлекаться частыми `halt` через OpenOCD при активном
  сетевом драйвере (возможны NDIS reset/таймауты); для проверки достаточно
  коротких halt или чтения через приложение/UART.
