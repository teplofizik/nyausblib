/*
 * nyausb ESP32-S3 AVRISP mkII (V2 protocol) programmer with real ISP/PDI pins.
 *
 * ISP bit-banged SPI mode 0 + RESET:
 *   SCK   = GPIO4  -> AVR SCK   (Arduino Nano D13)
 *   MOSI  = GPIO5  -> AVR MOSI  (Arduino Nano D11)
 *   MISO  = GPIO6  <- AVR MISO  (Arduino Nano D12, via 1k/2k divider if the
 *                               target runs at 5 V)
 *   RESET = GPIO7  -> AVR RESET (Arduino Nano RESET)
 *
 * PDI (XMEGA, XPROG protocol): PDI_CLK = GPIO6 (MISO line),
 * PDI_DATA = GPIO4 (SCK line, bidirectional). GPIO5/GPIO7 unused.
 * VID:PID 1209:0007, bulk OUT 0x01 / IN 0x81.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_task_wdt.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "nyausb/nyausb.h"
#include "nyausb/avrisp.h"
#include "nyausb_backend_esp32s3.h"

#define PIN_SCK 4
#define PIN_MOSI 5
#define PIN_MISO 6
#define PIN_RESET 7

static const char *TAG = "avrisp_hw";

static nyausb_avrisp_t s_avr;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

/* Half-period of SCK in microseconds (minimum 2 us -> about 200 kHz max
 * with bit-bang overhead; safe for 1 MHz AVR targets and above). */
static uint32_t s_half_us = 4u;

/* SPI clock frequencies for AVRISP mkII SCK_DURATION indices (Atmel table). */
static const uint32_t s_sck_hz[] = {
    8000000u, 4000000u, 2000000u, 1000000u, 500000u, 250000u, 125000u,
    91472u, 87185u, 83099u, 79204u, 75492u, 71954u, 68582u, 65368u,
    62304u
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

static void isp_gpio_init(void)
{
    pin_cfg(PIN_SCK, GPIO_MODE_INPUT, false);
    pin_cfg(PIN_MOSI, GPIO_MODE_INPUT, false);
    pin_cfg(PIN_MISO, GPIO_MODE_INPUT, true);
    pin_cfg(PIN_RESET, GPIO_MODE_INPUT, true);
}

static uint8_t isp_transfer(void *user, uint8_t out)
{
    uint8_t in = 0u;
    int i;

    (void)user;
    for (i = 7; i >= 0; i--) {
        gpio_set_level(PIN_MOSI, ((out >> i) & 1u) ? 1 : 0);
        esp_rom_delay_us(s_half_us);
        gpio_set_level(PIN_SCK, 1);
        esp_rom_delay_us(s_half_us);
        if (gpio_get_level(PIN_MISO) != 0) {
            in |= (uint8_t)(1u << i);
        }
        gpio_set_level(PIN_SCK, 0);
    }
    return in;
}

static void isp_set_reset(void *user, bool asserted, uint8_t polarity)
{
    (void)user;
    if (asserted) {
        /* polarity 1: active low; polarity 0: active high. */
        int level = (polarity != 0u) ? 0 : 1;
        gpio_set_level(PIN_RESET, level);
        gpio_set_direction(PIN_RESET, GPIO_MODE_OUTPUT);
    } else {
        /* Release RESET to high-Z (target pull-up keeps it inactive). */
        gpio_set_direction(PIN_RESET, GPIO_MODE_INPUT);
    }
}

static void isp_set_sck(void *user, uint8_t duration)
{
    uint32_t freq;
    uint32_t half;

    (void)user;
    if (duration < (uint8_t)(sizeof(s_sck_hz) / sizeof(s_sck_hz[0]))) {
        freq = s_sck_hz[duration];
    } else {
        freq = 50000u;
    }
    half = (500000u + freq - 1u) / freq;
    if (half < 2u) {
        half = 2u;
    }
    s_half_us = half;
}

static void isp_enable(void *user, bool enabled)
{
    (void)user;
    if (enabled) {
        gpio_set_level(PIN_SCK, 0);
        gpio_set_level(PIN_MOSI, 0);
        gpio_set_direction(PIN_SCK, GPIO_MODE_OUTPUT);
        gpio_set_direction(PIN_MOSI, GPIO_MODE_OUTPUT);
        gpio_set_direction(PIN_RESET, GPIO_MODE_INPUT);
    } else {
        gpio_set_direction(PIN_SCK, GPIO_MODE_INPUT);
        gpio_set_direction(PIN_MOSI, GPIO_MODE_INPUT);
        gpio_set_direction(PIN_RESET, GPIO_MODE_INPUT);
    }
}

static void isp_delay_ms(void *user, uint16_t ms)
{
    (void)user;
    if (ms == 0u) {
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(ms));
}

/* ------------------------------------------------------------------------- */
/* PDI bit-bang (XMEGA XPROG): PDI_CLK = MISO pin (GPIO6),                  */
/* PDI_DATA = SCK pin (GPIO4, bidirectional).                                */
/* ------------------------------------------------------------------------- */

#define PIN_PDI_CLK PIN_MISO
#define PIN_PDI_DATA PIN_SCK
#define PDI_HALF_US 4u

static uint8_t s_pdi_tx;
static portMUX_TYPE s_pdi_mux = portMUX_INITIALIZER_UNLOCKED;
static int s_pdi_crit_depth;
static volatile int s_pdi_connected;
static SemaphoreHandle_t s_pdi_mutex;

static void pdi_crit_enter(void)
{
    if (s_pdi_crit_depth++ == 0) {
        if (s_pdi_mutex != NULL) {
            xSemaphoreTake(s_pdi_mutex, portMAX_DELAY);
        }
        portENTER_CRITICAL(&s_pdi_mux);
    }
}

static void pdi_crit_exit(void)
{
    if (--s_pdi_crit_depth == 0) {
        portEXIT_CRITICAL(&s_pdi_mux);
        if (s_pdi_mutex != NULL) {
            xSemaphoreGive(s_pdi_mutex);
        }
    }
}

static void pdi_lock(void *user)
{
    (void)user;
}

static void pdi_unlock(void *user)
{
    (void)user;
}

/* PDI_CLK idles high: data changes on the falling edge, sampled on rising. */
static void pdi_tx_bit(bool high)
{
    gpio_set_level(PIN_PDI_CLK, 0);
    gpio_set_level(PIN_PDI_DATA, high ? 1 : 0);
    esp_rom_delay_us(PDI_HALF_US);
    gpio_set_level(PIN_PDI_CLK, 1);
    esp_rom_delay_us(PDI_HALF_US);
}

static bool pdi_rx_bit(void)
{
    int v;

    /* Sample just before the rising edge (target updates data at the edge). */
    gpio_set_level(PIN_PDI_CLK, 0);
    esp_rom_delay_us(PDI_HALF_US / 2u);
    v = gpio_get_level(PIN_PDI_DATA);
    esp_rom_delay_us(PDI_HALF_US - PDI_HALF_US / 2u);
    gpio_set_level(PIN_PDI_CLK, 1);
    esp_rom_delay_us(PDI_HALF_US);
    return v != 0;
}

static void pdi_switch_tx(void)
{
    if (s_pdi_tx == 0u) {
        int i;

        /* Keep DATA high and emit idle clocks like Atmel-ICE (no break). */
        gpio_set_level(PIN_PDI_DATA, 1);
        pin_cfg(PIN_PDI_DATA, GPIO_MODE_INPUT_OUTPUT, true);
        gpio_set_level(PIN_PDI_DATA, 1);
        s_pdi_tx = 1u;
        for (i = 0; i < 2; i++) {
            pdi_tx_bit(true);
        }
    }
}

static void pdi_switch_rx(void)
{
    if (s_pdi_tx != 0u) {
        /* Release the line immediately; the target inserts its guard time
         * as idle (high) bits, which the start-bit search skips. */
        pin_cfg(PIN_PDI_DATA, GPIO_MODE_INPUT, true);
        s_pdi_tx = 0u;
    }
}

static void pdi_connect(void *user)
{
    int i;

    (void)user;
    pdi_crit_enter();
    pin_cfg(PIN_MOSI, GPIO_MODE_INPUT, false);
    pin_cfg(PIN_RESET, GPIO_MODE_INPUT, true);
    /*
     * Same sequence as LUFA XPROGTarget_EnableTargetPDI():
     * PDI_CLK idle high / PDI_DATA low for 100 us, then PDI_DATA high for
     * 20 us, then two idle frames (24 clocks with data high).
     */
    gpio_set_level(PIN_PDI_CLK, 1);
    pin_cfg(PIN_PDI_CLK, GPIO_MODE_OUTPUT, false);
    gpio_set_level(PIN_PDI_CLK, 1);
    gpio_set_level(PIN_PDI_DATA, 0);
    pin_cfg(PIN_PDI_DATA, GPIO_MODE_INPUT_OUTPUT, true);
    gpio_set_level(PIN_PDI_DATA, 0);
    s_pdi_tx = 1u;
    esp_rom_delay_us(100u);
    gpio_set_level(PIN_PDI_DATA, 1);
    esp_rom_delay_us(20u);
    for (i = 0; i < 24; i++) {
        pdi_tx_bit(true);
    }
    s_pdi_connected = 1;
    pdi_crit_exit();
}

static void pdi_disconnect(void *user)
{
    (void)user;
    s_pdi_connected = 0;
    pdi_crit_enter();
    s_pdi_tx = 0u;
    pin_cfg(PIN_PDI_CLK, GPIO_MODE_INPUT, false);
    pin_cfg(PIN_PDI_DATA, GPIO_MODE_INPUT, true);
    pin_cfg(PIN_MOSI, GPIO_MODE_INPUT, false);
    pin_cfg(PIN_RESET, GPIO_MODE_INPUT, true);
    pdi_crit_exit();
}

static bool pdi_send(void *user, uint8_t byte)
{
    uint8_t parity = 0u;
    int i;

    (void)user;
    pdi_crit_enter();
    pdi_switch_tx();
    pdi_tx_bit(false); /* start bit */
    for (i = 0; i < 8; i++) {
        bool b = ((byte >> i) & 1u) != 0u;
        if (b) {
            parity ^= 1u;
        }
        pdi_tx_bit(b);
    }
    pdi_tx_bit(parity != 0u);
    pdi_tx_bit(true); /* stop bit 1 */
    pdi_tx_bit(true); /* stop bit 2 */
    pdi_crit_exit();
    return true;
}

static bool pdi_recv(void *user, uint8_t *byte)
{
    uint8_t hist[12];
    int n = 0;
    int i;

    (void)user;
    if (byte == NULL) {
        return false;
    }
    memset(hist, 0, sizeof(hist));
    pdi_crit_enter();
    if (s_pdi_tx != 0u) {
        /* Atmel-ICE drives two idle high bits after the host frame before
         * releasing PDI_DATA for the target response. */
        pdi_tx_bit(true);
        pdi_tx_bit(true);
    }
    pdi_switch_rx();
    /* Target response frame: start(0), 8 data LSB, even parity, 2 stop. */
    for (i = 0; i < 120; i++) {
        bool b = pdi_rx_bit();
        int k;

        for (k = 0; k < 11; k++) {
            hist[k] = hist[k + 1];
        }
        hist[11] = b ? 1u : 0u;
        if (n < 12) {
            n++;
        }
        if (n >= 12 && hist[0] == 0u && hist[10] == 1u && hist[11] == 1u) {
            uint8_t value = 0u;
            uint8_t parity = 0u;

            for (k = 0; k < 8; k++) {
                if (hist[1 + k] != 0u) {
                    value |= (uint8_t)(1u << k);
                    parity ^= 1u;
                }
            }
            if (parity == hist[9]) {
                *byte = value;
                pdi_crit_exit();
                return true;
            }
        }
    }
    pdi_crit_exit();
    return false;
}

/* PDI_CLK must keep ticking or the XMEGA disables PDI after ~100 us.
 * Emitting a few idle clocks (DATA high) between USB events keeps the
 * target alive even while the host reads a multi-packet bulk reply. */
static void pdi_keepalive_pulse(void)
{
    if (s_pdi_connected == 0) {
        return;
    }
    pdi_crit_enter();
    pdi_switch_tx();
    for (int i = 0; i < 16; i++) {
        pdi_tx_bit(true);
    }
    pdi_crit_exit();
}

static void usb_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (nyausb_task_step(&s_dev)) {
            pdi_keepalive_pulse();
        } else if (s_pdi_connected != 0) {
            pdi_keepalive_pulse();
        } else if (s_avr.xprog_active == 0u) {
            vTaskDelay(1);
        }
    }
}

void app_main(void)
{
    nyausb_avrisp_config_t ac;
    nyausb_avrisp_callbacks_t cb;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    s_pdi_mutex = xSemaphoreCreateMutex();
    if (s_pdi_mutex == NULL) {
        ESP_LOGE(TAG, "PDI mutex allocation failed");
        return;
    }

    /* usb_task runs a tight PDI bit-bang/keep-alive loop on core 0 and must
     * not be preempted by vTaskDelay.  The idle task on core 0 therefore
     * never runs; unsubscribe it from the Task WDT so the periodic WDT
     * warning (UART logging) does not pause PDI_CLK after 5 seconds. */
    (void)esp_task_wdt_delete(xTaskGetIdleTaskHandleForCore(0));

    isp_gpio_init();

    nyausb_avrisp_config_defaults(&ac);
    memset(&cb, 0, sizeof(cb));
    cb.transfer = isp_transfer;
    cb.set_reset = isp_set_reset;
    cb.set_sck = isp_set_sck;
    cb.enable = isp_enable;
    cb.delay_ms = isp_delay_ms;
    cb.pdi_connect = pdi_connect;
    cb.pdi_disconnect = pdi_disconnect;
    cb.pdi_send = pdi_send;
    cb.pdi_recv = pdi_recv;
    cb.pdi_lock = pdi_lock;
    cb.pdi_unlock = pdi_unlock;
    ac.interface_string = rom_str("AVRISP");
    ac.build_number_low = 4u;
    ac.build_number_high = 5u;
    ac.hw_version = 3u;
    ac.sw_major = 1u;
    ac.sw_minor = 2u;
    ac.vtarget = 50u;
    ac.sck_duration = 6u;
    ac.reset_polarity = 1u;
    ac.discharge_delay = 7u;
    ac.poll_limit = 200u;
    nyausb_avrisp_init(&s_avr, NULL, &ac, &cb);

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0007u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.device_class = 0xFFu;
    s_cfg.device_subclass = 0x00u;
    s_cfg.device_protocol = 0x00u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb AVRISP");
    s_cfg.serial = rom_str("ESP32S3-AVRISP");

    functions[0] = &s_avr.function;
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
    ESP_LOGI(TAG, "nyausb AVRISP GPIO ISP/PDI started (SCK/PDI_DATA=%d MOSI=%d MISO/PDI_CLK=%d RST=%d)",
             PIN_SCK, PIN_MOSI, PIN_MISO, PIN_RESET);

    (void)xTaskCreatePinnedToCore(usb_task, "nyausb", 4096, NULL, 10, NULL, 0);
}
