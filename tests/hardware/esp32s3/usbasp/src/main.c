/*
 * nyausb ESP32-S3 USBasp programmer with TPI support (vendor control EP0).
 *
 * Bit-banged ISP + TPI on shared pins:
 *   SCK / TPICLK = GPIO4  -> AVR SCK   / TPI CLK  (Nano D13)
 *   MOSI / TPIDATA = GPIO5 -> AVR MOSI / TPI DATA (Nano D11), open-drain
 *   MISO         = GPIO6  <- AVR MISO  (Nano D12, 1k/2k divider for 5V)
 *   RESET        = GPIO7  -> AVR RESET (Nano RESET)
 *
 * VID:PID 16C0:05DC, manufacturer "www.fischl.de", product "USBasp".
 * WCID OS descriptors request WinUSB automatically on Windows.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "esp_rom_sys.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nyausb/nyausb.h"
#include "nyausb_backend_esp32s3.h"

#define PIN_SCK 4
#define PIN_MOSI 5
#define PIN_MISO 6
#define PIN_RESET 7

static const char *TAG = "usbasp";

static nyausb_usbasp_t s_usbasp;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static uint32_t s_isp_half_us = 4u;
static uint32_t s_tpi_half_us = 2u;

/* USBasp ISP SCK options 1..13 -> nominal frequency in Hz. */
static const uint32_t s_isp_hz[] = {
    0u, 500u, 1000u, 2000u, 4000u, 8000u, 16000u, 32000u,
    93750u, 187500u, 375000u, 750000u, 1500000u, 3000000u
};

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static void pin_cfg(int pin, gpio_mode_t mode, bool pull_up)
{
    gpio_config_t io;

    memset(&io, 0, sizeof(io));
    io.pin_bit_mask = (1ULL << pin);
    io.mode = mode;
    io.pull_up_en = pull_up ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    (void)gpio_config(&io);
}

static void io_init(void)
{
    pin_cfg(PIN_SCK, GPIO_MODE_INPUT, false);
    pin_cfg(PIN_MOSI, GPIO_MODE_INPUT, false);
    pin_cfg(PIN_MISO, GPIO_MODE_INPUT, true);
    pin_cfg(PIN_RESET, GPIO_MODE_INPUT, true);
}

/* ------------------------------------------------------------------------- */
/* AVR ISP bit-bang (SPI mode 0, MSB first)                                  */
/* ------------------------------------------------------------------------- */

static void isp_enable(void *user, bool enabled)
{
    (void)user;
    if (enabled) {
        gpio_set_level(PIN_SCK, 0);
        gpio_set_level(PIN_MOSI, 0);
        gpio_set_level(PIN_RESET, 1);
        gpio_set_direction(PIN_SCK, GPIO_MODE_OUTPUT);
        gpio_set_direction(PIN_MOSI, GPIO_MODE_OUTPUT);
        gpio_set_direction(PIN_RESET, GPIO_MODE_OUTPUT);
        pin_cfg(PIN_MISO, GPIO_MODE_INPUT, true);
    } else {
        gpio_set_direction(PIN_SCK, GPIO_MODE_INPUT);
        gpio_set_direction(PIN_MOSI, GPIO_MODE_INPUT);
        gpio_set_direction(PIN_RESET, GPIO_MODE_INPUT);
        pin_cfg(PIN_MISO, GPIO_MODE_INPUT, false);
    }
}

static void isp_set_reset(void *user, bool asserted)
{
    (void)user;
    gpio_set_level(PIN_RESET, asserted ? 0 : 1);
}

static void isp_set_sck(void *user, uint8_t option)
{
    uint32_t freq;
    uint32_t half;

    (void)user;
    if (option >= (uint8_t)(sizeof(s_isp_hz) / sizeof(s_isp_hz[0])) ||
        option == 0u) {
        option = NYAUSB_USBASP_SCK_93K;
    }
    freq = s_isp_hz[option];
    half = (500000u + freq - 1u) / freq;
    if (half < 2u) {
        half = 2u;
    }
    s_isp_half_us = half;
}

static uint8_t isp_transfer(void *user, uint8_t out)
{
    uint8_t in = 0u;
    int i;

    (void)user;
    for (i = 7; i >= 0; i--) {
        gpio_set_level(PIN_MOSI, ((out >> i) & 1u) ? 1 : 0);
        esp_rom_delay_us(s_isp_half_us);
        gpio_set_level(PIN_SCK, 1);
        esp_rom_delay_us(s_isp_half_us);
        if (gpio_get_level(PIN_MISO) != 0) {
            in |= (uint8_t)(1u << i);
        }
        gpio_set_level(PIN_SCK, 0);
    }
    return in;
}

/* ------------------------------------------------------------------------- */
/* TPI bit-bang (TPIDATA on GPIO5 as open-drain with pull-up)                */
/* ------------------------------------------------------------------------- */

static int tpi_bit(bool tx_high)
{
    int sample;

    /* Open-drain: level 0 drives low, level 1 releases the line (pull-up). */
    gpio_set_level(PIN_MOSI, tx_high ? 1 : 0);
    esp_rom_delay_us(s_tpi_half_us);
    gpio_set_level(PIN_SCK, 1);
    sample = gpio_get_level(PIN_MOSI);
    esp_rom_delay_us(s_tpi_half_us);
    gpio_set_level(PIN_SCK, 0);
    return sample;
}

static void tpi_connect(void *user, uint16_t delay)
{
    uint32_t half = (delay <= 1u) ? 2u : (uint32_t)delay;
    int i;

    (void)user;
    if (half > 1000u) {
        half = 1000u;
    }
    s_tpi_half_us = half;

    gpio_set_level(PIN_SCK, 0);
    gpio_set_direction(PIN_SCK, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_MOSI, 1);
    pin_cfg(PIN_MOSI, GPIO_MODE_INPUT_OUTPUT_OD, true);
    pin_cfg(PIN_MISO, GPIO_MODE_INPUT, false);
    gpio_set_level(PIN_RESET, 1);
    gpio_set_direction(PIN_RESET, GPIO_MODE_OUTPUT);

    /* TPI activation: RESET high, then low (TPI enabled), 32 clocks. */
    esp_rom_delay_us(1000u);
    gpio_set_level(PIN_RESET, 0);
    esp_rom_delay_us(5000u);
    for (i = 0; i < 32; i++) {
        (void)tpi_bit(true);
    }
}

static void tpi_disconnect(void *user)
{
    (void)user;
    esp_rom_delay_us(3200u);
    gpio_set_level(PIN_RESET, 1);
    esp_rom_delay_us(1600u);
    gpio_set_level(PIN_RESET, 0);
    esp_rom_delay_us(1600u);
    gpio_set_direction(PIN_SCK, GPIO_MODE_INPUT);
    gpio_set_direction(PIN_MOSI, GPIO_MODE_INPUT);
    pin_cfg(PIN_MOSI, GPIO_MODE_INPUT, false);
    gpio_set_direction(PIN_RESET, GPIO_MODE_INPUT);
}

static void tpi_send(void *user, uint8_t byte)
{
    uint8_t parity = 0u;
    int i;

    (void)user;
    (void)tpi_bit(false); /* start bit */
    for (i = 0; i < 8; i++) {
        bool b = ((byte >> i) & 1u) != 0u;
        if (b) {
            parity ^= 1u;
        }
        (void)tpi_bit(b);
    }
    (void)tpi_bit(parity != 0u);
    (void)tpi_bit(true); /* stop bit 1 */
    (void)tpi_bit(true); /* stop bit 2 */
}

static uint8_t tpi_recv(void *user)
{
    uint8_t value = 0u;
    uint8_t parity = 0u;
    bool found = false;
    bool pbit;
    int i;

    (void)user;
    /* Wait for start bit (low level) for up to 192 bit times. */
    for (i = 0; i < 192; i++) {
        if (tpi_bit(true) == 0) {
            found = true;
            break;
        }
    }
    if (!found) {
        return 0u;
    }
    for (i = 0; i < 8; i++) {
        bool b = tpi_bit(true) != 0;
        if (b) {
            value |= (uint8_t)(1u << i);
            parity ^= 1u;
        }
    }
    pbit = tpi_bit(true) != 0;
    if ((bool)(parity != 0u) != pbit) {
        return 0u; /* parity error */
    }
    (void)tpi_bit(true); /* stop bit 1 */
    (void)tpi_bit(true); /* stop bit 2 */
    return value;
}

static void delay_ms(void *user, uint16_t ms)
{
    (void)user;
    if (ms == 0u) {
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(ms));
}

static void usb_task(void *arg)
{
    (void)arg;
    for (;;) {
        nyausb_task(&s_dev);
        vTaskDelay(1);
    }
}

void app_main(void)
{
    nyausb_usbasp_config_t ac;
    nyausb_usbasp_callbacks_t cb;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    io_init();

    nyausb_usbasp_config_defaults(&ac);
    memset(&cb, 0, sizeof(cb));
    cb.isp_enable = isp_enable;
    cb.isp_set_reset = isp_set_reset;
    cb.isp_set_sck = isp_set_sck;
    cb.isp_transfer = isp_transfer;
    cb.tpi_connect = tpi_connect;
    cb.tpi_disconnect = tpi_disconnect;
    cb.tpi_send = tpi_send;
    cb.tpi_recv = tpi_recv;
    cb.delay_ms = delay_ms;
    ac.interface_string = rom_str("USBasp");
    ac.capabilities = NYAUSB_USBASP_CAP_TPI;
    ac.poll_limit = NYAUSB_USBASP_DEFAULT_POLL_LIMIT;
    nyausb_usbasp_init(&s_usbasp, NULL, &ac, &cb);

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x16C0u;
    s_cfg.pid = 0x05DCu;
    s_cfg.bcd_device = 0x0108u;
    s_cfg.device_class = 0xFFu;
    s_cfg.device_subclass = 0x00u;
    s_cfg.device_protocol = 0x00u;
    s_cfg.max_power = 100u;
    s_cfg.manufacturer = rom_str("www.fischl.de");
    s_cfg.product = rom_str("USBasp");
    s_cfg.serial = rom_str("ESP32S3-USBASP");

    functions[0] = &s_usbasp.function;
    s_backend = nyausb_backend_esp32s3();
    status = nyausb_init(&s_dev, &s_backend, &s_cfg, functions, 1u);
    if (status != NYAUSB_OK) {
        ESP_LOGE(TAG, "nyausb_init failed: %u", (unsigned)status);
        return;
    }
    status = nyausb_set_connected(&s_dev, true);
    if (status != NYAUSB_OK) {
        ESP_LOGE(TAG, "nyausb_set_connected failed: %u", (unsigned)status);
        return;
    }
    ESP_LOGI(TAG, "nyausb USBasp/TPI started (SCK=%d MOSI/TPIDATA=%d MISO=%d RST=%d)",
             PIN_SCK, PIN_MOSI, PIN_MISO, PIN_RESET);

    (void)xTaskCreate(usb_task, "nyausb", 4096, NULL, 10, NULL);
}
