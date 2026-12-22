# CDC-ACM

Функция `nyausb::cdc_acm` реализует виртуальный последовательный порт USB
(Communication Device Class, Abstract Control Model). Исходники:
`src/functions/cdc_acm/cdc_acm.c`, публичный API — `include/nyausb/cdc_acm.h`.

Функция использует только публичный API ядра и не содержит платформенного
кода. Один экземпляр `nyausb_cdc_acm_t` занимает одну пару интерфейсов
(communication + data) и три эндпоинта.

## Дескрипторы

| Что | Значение |
|---|---|
| IAD | class `0x02` CDC, subclass `0x02` ACM, protocol `0x01` AT |
| Communication interface | class `0x02`, subclass `0x02`, protocol `0x01`, 1 endpoint |
| Data interface | class `0x0A`, subclass `0x00`, protocol `0x00`, 2 endpoints |
| Notification endpoint | interrupt IN, 16 байт, interval 16 мс |
| Bulk IN | 64 байта |
| Bulk OUT | 64 байта |

Функциональные дескрипторы communication interface:

- Header: bcdCDC 1.10;
- Call Management: `bmCapabilities = 0x00`, `bDataInterface` = номер data
  interface;
- ACM: `bmCapabilities = 0x02` (Set/Get_Line_Coding, Set_Control_Line_State,
  Serial_State notification);
- Union: communication interface + data interface.

Строка интерфейса (UTF-8, `nyausb_rom_t`) необязательна: если
`cdc->interface_string.size > 0`, она регистрируется в `declare()` и
используется как `iInterface` обоих интерфейсов.

## Память и конфигурация

Размеры кольцевых буферов задаются в `nyausb/config.h` (или через
`NYAUSB_CONFIG_HEADER`):

- `NYAUSB_CDC_ACM_RX_BUFFER_SIZE` — по умолчанию 128, минимум 64;
- `NYAUSB_CDC_ACM_TX_BUFFER_SIZE` — по умолчанию 128, минимум 64.

Дополнительно в контексте функции находятся два staging-буфера по 64 байта,
буфер уведомления 10 байт и поля состояния. Динамическая память не
используется.

## Инициализация

```c
#include "nyausb/nyausb.h"

static nyausb_cdc_acm_t cdc;
static nyausb_device_t dev;

nyausb_cdc_acm_config_t cdc_cfg;
nyausb_cdc_acm_callbacks_t cdc_cb;

memset(&cdc_cfg, 0, sizeof(cdc_cfg));
memset(&cdc_cb, 0, sizeof(cdc_cb));
cdc_cfg.interface_string = nyausb_rom_ram("CDC Port", 8u); /* необязательно */
cdc_cb.rx_ready = on_cdc_rx;          /* необязательно */
cdc_cb.line_state = on_line_state;    /* необязательно */
nyausb_cdc_acm_init(&cdc, &app_ctx, &cdc_cfg, &cdc_cb);

static nyausb_function_t *const functions[] = { &cdc.function };

nyausb_init(&dev, &backend, &device_cfg, functions, 1u);
nyausb_set_connected(&dev, true);
```

`backend`, `device_cfg` и буферы USB-контроллера предоставляются
приложением/бэкендом. В `nyausb_function_t *const functions[]` передаётся
указатель `&cdc.function`.

После инициализации в главном цикле или задаче:

```c
nyausb_task(&dev);

uint8_t buf[64];
uint16_t n = nyausb_cdc_acm_read(&cdc, buf, sizeof(buf));
if (n > 0u) {
    /* обработать принятые байты */
}

uint16_t accepted = nyausb_cdc_acm_write(&cdc, data, data_len);
```

## Class-запросы

| Запрос | Поддержка |
|---|---|
| `SET_LINE_CODING` (0x20) | Принимает 7 байт через OUT data stage, проверяет `stop_bits` (0..2), `parity` (0..4), `data_bits` (5, 6, 7, 8, 16). При успехе обновляет coding и вызывает `line_coding`. |
| `GET_LINE_CODING` (0x21) | Возвращает 7 байт текущего line coding. |
| `SET_CONTROL_LINE_STATE` (0x22) | Без data stage. Сохраняет DTR/RTS в младших двух битах `wValue`, вызывает `line_state`. |
| `SEND_BREAK` (0x23), comm features, прочие | STALL (не рекламируются в ACM capabilities). |

Запросы принимаются только для communication interface и только при
`wIndex` с нулевым старшим байтом. Запрос к data interface завершается STALL.

Начальный line coding — 115200 8N1. Значение сбрасывается к начальному при
`configured(true)` и `configured(false)` (а также при сбросе шины, который
приводит к deconfigure).

## Передача данных

### RX (host → device)

- После `configured(true)` функция запускает `nyausb_ep_read()` на bulk OUT
  буфер размера 64 байта.
- При завершении трансфера данные копируются в кольцевой RX-буфер и
  вызывается `rx_ready` (если задан). Приложение читает данные через
  `nyausb_cdc_acm_read()`.
- OUT-эндпоинт перевзводится только если в кольце есть место под целый
  пакет (64 байта). Иначе хост получает NAK (backpressure), пока приложение
  не освободит место чтением.
- Короткие пакеты и zero-length OUT-пакеты обрабатываются корректно:
  zero-length пакет не добавляет данных и не вызывает `rx_ready`.
- При ошибке трансфера данные не добавляются, эндпоинт перевзводится.
- При `SET_FEATURE(ENDPOINT_HALT)` от хоста ожидающий OUT-read отменяется
  ядром/бэкендом; функция сбрасывает `rx_busy`. После
  `CLEAR_FEATURE(ENDPOINT_HALT)` (`ep_halt(false)`) OUT-read перевзводится,
  если в кольце есть место.

### TX (device → host)

- `nyausb_cdc_acm_write()` копирует столько байт, сколько помещается в
  TX-кольцо, и возвращает число принятых байт. Если функция не
  сконфигурирована, возвращается 0.
- Передача стартует автоматически: из кольца берётся до 64 байт в
  staging-буфер, запускается bulk IN трансфер. Пока трансфер в полёте,
  новые данные остаются в кольце.
- `nyausb_cdc_acm_tx_available()` возвращает свободное место в кольце.
  Байты, уже переданные в staging-буфер и находящиеся в полёте, в кольце не
  учитываются.
- При успешном завершении data-трансфера вызывается `tx_done`, после чего:
  - если в кольце есть данные — автоматически стартует следующий трансфер;
  - если очередь пуста и трансфер был ровно 64 байта — запускается
    отдельный zero-length IN трансфер (завершающий ZLP); его завершение не
    вызывает `tx_done`;
  - если приложение добавило данные, пока ZLP в полёте, они будут отправлены
    после завершения ZLP.
- При ошибке трансфера оставшиеся в кольце данные не теряются; передачу
  можно возобновить через `nyausb_cdc_acm_flush()`. Уже отправлявшийся
  staging-пакет при ошибке не восстанавливается.
- При `SET_FEATURE(ENDPOINT_HALT)` на bulk IN текущий трансфер (включая
  возможный ZLP) отменяется, его staging-данные теряются; данные, остающиеся
  в кольце, сохраняются. После `CLEAR_FEATURE(ENDPOINT_HALT)` отправка
  очереди возобновляется автоматически.

## Serial State notification

`nyausb_cdc_acm_notify_serial_state(cdc, state)` формирует 10-байтовый
пакет:

```text
A1 20 00 00 <comm_iface> 00 02 00 <state_lo> <state_hi>
```

и отправляет его через interrupt IN. Биты состояния — `NYAUSB_CDC_SERIAL_STATE_*`
(DCD, DSR, BREAK, RING, FRAMING, PARITY, OVERRUN). Пока предыдущее уведомление
в полёте, функция возвращает `NYAUSB_ERR_BUSY`. О завершении сообщает
callback `notify_done`.

## Колбэки

Все колбэки вызываются из task-контекста ядра:

- `line_state(cdc, user, dtr, rts)`;
- `line_coding(cdc, user, const nyausb_cdc_line_coding_t *)`;
- `rx_ready(cdc, user)`;
- `tx_done(cdc, user)` — успешное завершение data-трансфера (не ZLP);
- `notify_done(cdc, user, status)` — завершение notification-трансфера,
  `status` — `NYAUSB_XFER_OK`, `NYAUSB_XFER_STALL` или `NYAUSB_XFER_ERROR`.

Из колбэков разрешено вызывать публичный API функции и ядра. Длительные
операции в колбэках не допускаются.

## Ограничения

- Только Full Speed, одна пара интерфейсов на экземпляр функции.
- `SEND_BREAK` и comm features не поддерживаются и не рекламируются.
- Нет автоматической отправки Serial State при изменении DTR/RTS: состояние
  линии доступно через `nyausb_cdc_acm_line_state()`, а уведомление при
  необходимости отправляет приложение.
- Нет аппаратного управления потоком (RTS/CTS) на стороне данных.
- При ошибке TX уже начатый staging-пакет не восстанавливается.

## Host-тесты

`tests/host/test_cdc_acm.c` (CTest-имя `nyausb.cdc_acm`) проверяет:

- полный configuration descriptor (IAD, интерфейсы, functional descriptors,
  эндпоинты);
- строку интерфейса;
- начальный line coding, `SET/GET_LINE_CODING`, валидацию и короткие/длинные
  data stage;
- `SET_CONTROL_LINE_STATE`, DTR/RTS и колбэки;
- RX backpressure при заполненном кольце, кольцевой буфер, короткие и
  zero-length пакеты;
- TX: короткие пакеты, 64-байтный пакет с завершающим ZLP, очередь, переполнение
  кольца, кольцевой буфер, ошибку с возобновлением через `flush()`, данные,
  добавленные во время ZLP;
- Serial State notification: формат, `BUSY`, ошибка и повторная отправка;
- работу CDC в составном устройстве с другой функцией (интерфейсы CDC
  начинаются не с 0) и reset;
- halt/clear bulk OUT и IN: отмену ожидающего OUT-read и in-flight IN-пакета,
  сохранение очереди и восстановление передачи после снятия halt.
