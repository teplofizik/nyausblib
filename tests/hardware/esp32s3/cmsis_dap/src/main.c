/*
 * nyausb ESP32-S3 CMSIS-DAP (SWD) firmware.
 *
 * VID:PID 1209:000F, HID CMSIS-DAP v1. SWD is bit-banged on GPIO:
 *   SWCLK/TCK = GPIO4
 *   SWDIO/TMS = GPIO5
 *   nRESET    = GPIO6  (open-drain with pull-up)
 * TDI/TDO/nTRST are reserved for a future JTAG transport (not enabled here).
 */
#include <stddef.h>
#include <string.h>

#include "esp_log.h"
#include "esp_rom_sys.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nyausb/nyausb.h"
#include "nyausb/cmsis_dap.h"
#include "nyausb_backend_esp32s3.h"

#define PIN_SWCLK 4
#define PIN_SWDIO 5
#define PIN_NRESET 6
#define PIN_TDI 7
#define PIN_TDO 15
#define PIN_NTRST 16

static const char *TAG = "cmsis_dap";

static nyausb_cmsis_dap_t s_dap;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static uint32_t s_delay_us;
static uint32_t s_clock_hz = 1000000u;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static void swd_delay_half(void)
{
    if (s_delay_us != 0u) {
        esp_rom_delay_us(s_delay_us);
    }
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

static void dap_io_init(void)
{
    pin_cfg(PIN_SWCLK, GPIO_MODE_INPUT_OUTPUT, false);
    pin_cfg(PIN_SWDIO, GPIO_MODE_INPUT_OUTPUT, true);
    pin_cfg(PIN_TDI, GPIO_MODE_INPUT_OUTPUT, false);
    pin_cfg(PIN_TDO, GPIO_MODE_INPUT, true);
    pin_cfg(PIN_NTRST, GPIO_MODE_INPUT_OUTPUT_OD, true);
    pin_cfg(PIN_NRESET, GPIO_MODE_INPUT_OUTPUT_OD, true);

    gpio_set_level(PIN_SWCLK, 0);
    gpio_set_level(PIN_SWDIO, 1);
    gpio_set_level(PIN_TDI, 1);
    gpio_set_level(PIN_NTRST, 1);
    gpio_set_level(PIN_NRESET, 1);
}

static void swdio_output_enable(void)
{
    gpio_set_level(PIN_SWDIO, 1);
    gpio_set_direction(PIN_SWDIO, GPIO_MODE_INPUT_OUTPUT);
}

static void swdio_input_enable(void)
{
    gpio_set_direction(PIN_SWDIO, GPIO_MODE_INPUT);
}

/* SWCLK idles low. Each bit ends with a falling edge (clock low, low phase
 * begins at the next call). */
static void swd_clock_cycle(void)
{
    swd_delay_half();
    gpio_set_level(PIN_SWCLK, 1);
    swd_delay_half();
    gpio_set_level(PIN_SWCLK, 0);
}

/* Change SWDIO while SWCLK is low, then generate the sampling rising edge. */
static void swd_write_bit(uint32_t bit)
{
    gpio_set_level(PIN_SWDIO, (bit & 1u) ? 1 : 0);
    swd_delay_half();
    gpio_set_level(PIN_SWCLK, 1);
    swd_delay_half();
    gpio_set_level(PIN_SWCLK, 0);
}

/* Sample on the high phase (stable data) and return the clock low. */
static uint32_t swd_read_bit(void)
{
    uint32_t bit;

    swd_delay_half();
    gpio_set_level(PIN_SWCLK, 1);
    swd_delay_half();
    bit = (uint32_t)gpio_get_level(PIN_SWDIO) & 1u;
    gpio_set_level(PIN_SWCLK, 0);
    return bit;
}

static uint8_t cb_connect(nyausb_cmsis_dap_t *dap, void *user, uint8_t port)
{
    (void)dap;
    (void)user;

    if (port == NYAUSB_CMSIS_DAP_PORT_DISABLED) {
        /* High-Z on clock/data, release resets. */
        gpio_set_direction(PIN_SWCLK, GPIO_MODE_INPUT);
        gpio_set_direction(PIN_SWDIO, GPIO_MODE_INPUT);
        gpio_set_direction(PIN_TDI, GPIO_MODE_INPUT);
        gpio_set_level(PIN_NTRST, 1);
        gpio_set_level(PIN_NRESET, 1);
        return NYAUSB_CMSIS_DAP_PORT_DISABLED;
    }
    if (port != NYAUSB_CMSIS_DAP_PORT_SWD) {
        return NYAUSB_CMSIS_DAP_PORT_DISABLED;
    }

    gpio_set_level(PIN_SWCLK, 0);
    gpio_set_direction(PIN_SWCLK, GPIO_MODE_INPUT_OUTPUT);
    gpio_set_level(PIN_SWDIO, 1);
    gpio_set_direction(PIN_SWDIO, GPIO_MODE_INPUT_OUTPUT);
    gpio_set_direction(PIN_TDI, GPIO_MODE_INPUT);
    gpio_set_level(PIN_NTRST, 1);
    gpio_set_level(PIN_NRESET, 1);
    return NYAUSB_CMSIS_DAP_PORT_SWD;
}

static uint8_t cb_set_pins(nyausb_cmsis_dap_t *dap, void *user,
                           uint8_t value, uint8_t select)
{
    uint8_t pins = 0u;

    (void)dap;
    (void)user;

    if ((select & NYAUSB_CMSIS_DAP_PIN_SWCLK_TCK) != 0u) {
        gpio_set_level(PIN_SWCLK,
                       ((value & NYAUSB_CMSIS_DAP_PIN_SWCLK_TCK) != 0u) ? 1 : 0);
    }
    if ((select & NYAUSB_CMSIS_DAP_PIN_SWDIO_TMS) != 0u) {
        gpio_set_direction(PIN_SWDIO, GPIO_MODE_INPUT_OUTPUT);
        gpio_set_level(PIN_SWDIO,
                       ((value & NYAUSB_CMSIS_DAP_PIN_SWDIO_TMS) != 0u) ? 1 : 0);
    }
    if ((select & NYAUSB_CMSIS_DAP_PIN_TDI) != 0u) {
        gpio_set_level(PIN_TDI,
                       ((value & NYAUSB_CMSIS_DAP_PIN_TDI) != 0u) ? 1 : 0);
    }
    if ((select & NYAUSB_CMSIS_DAP_PIN_NTRST) != 0u) {
        gpio_set_level(PIN_NTRST,
                       ((value & NYAUSB_CMSIS_DAP_PIN_NTRST) != 0u) ? 1 : 0);
    }
    if ((select & NYAUSB_CMSIS_DAP_PIN_NRESET) != 0u) {
        gpio_set_level(PIN_NRESET,
                       ((value & NYAUSB_CMSIS_DAP_PIN_NRESET) != 0u) ? 1 : 0);
    }

    if (gpio_get_level(PIN_SWCLK) != 0) {
        pins |= NYAUSB_CMSIS_DAP_PIN_SWCLK_TCK;
    }
    if (gpio_get_level(PIN_SWDIO) != 0) {
        pins |= NYAUSB_CMSIS_DAP_PIN_SWDIO_TMS;
    }
    if (gpio_get_level(PIN_TDI) != 0) {
        pins |= NYAUSB_CMSIS_DAP_PIN_TDI;
    }
    if (gpio_get_level(PIN_TDO) != 0) {
        pins |= NYAUSB_CMSIS_DAP_PIN_TDO;
    }
    if (gpio_get_level(PIN_NTRST) != 0) {
        pins |= NYAUSB_CMSIS_DAP_PIN_NTRST;
    }
    if (gpio_get_level(PIN_NRESET) != 0) {
        pins |= NYAUSB_CMSIS_DAP_PIN_NRESET;
    }
    return pins;
}

static nyausb_status_t cb_set_clock(nyausb_cmsis_dap_t *dap, void *user,
                                    uint32_t hz)
{
    (void)dap;
    (void)user;

    if (hz == 0u) {
        return NYAUSB_ERR_INVALID;
    }
    s_clock_hz = hz;
    s_delay_us = 500000u / hz;
    if (s_delay_us == 0u) {
        s_delay_us = 1u; /* cap actual SWCLK at ~500 kHz */
    }
    return NYAUSB_OK;
}

static void swj_sequence_impl(nyausb_cmsis_dap_t *dap, void *user,
                              uint32_t count, const uint8_t *data)
{
    uint32_t val = 0u;
    uint32_t n = 0u;

    (void)dap;
    (void)user;

    swdio_output_enable();
    while (count-- != 0u) {
        if (n == 0u) {
            val = *data++;
            n = 8u;
        }
        swd_write_bit(val & 1u);
        val >>= 1;
        n--;
    }
}

static uint8_t swd_transfer_impl(nyausb_cmsis_dap_t *dap, void *user,
                                 uint32_t request, uint32_t *data)
{
    uint32_t ack = 0u;
    uint32_t bit;
    uint32_t val;
    uint32_t parity;
    uint32_t n;
    uint32_t turnaround = dap->swd_turnaround;
    bool data_phase = (dap->swd_data_phase != 0u);
    bool rnw = ((request & NYAUSB_CMSIS_DAP_XFER_RNW) != 0u);

    (void)user;

    /* Packet request. */
    parity = 0u;
    swdio_output_enable();
    swd_write_bit(1u); /* Start */
    bit = (request >> 0) & 1u; /* APnDP */
    swd_write_bit(bit);
    parity += bit;
    bit = (request >> 1) & 1u; /* RnW */
    swd_write_bit(bit);
    parity += bit;
    bit = (request >> 2) & 1u; /* A2 */
    swd_write_bit(bit);
    parity += bit;
    bit = (request >> 3) & 1u; /* A3 */
    swd_write_bit(bit);
    parity += bit;
    swd_write_bit(parity & 1u); /* Parity */
    swd_write_bit(0u);          /* Stop */
    swd_write_bit(1u);          /* Park */

    /* Release SWDIO after the Park falling edge and wait for the ACK phase.
     * swd_read_bit() supplies the low half-period before ACK[0]. */
    swdio_input_enable();
    for (n = 1u; n < turnaround; n++) {
        swd_clock_cycle();
    }
    bit = swd_read_bit();
    ack = bit;
    bit = swd_read_bit();
    ack |= (bit << 1);
    bit = swd_read_bit();
    ack |= (bit << 2);

    if (ack == NYAUSB_CMSIS_DAP_ACK_OK) {
        uint8_t result = NYAUSB_CMSIS_DAP_ACK_OK;

        if (rnw) {
            val = 0u;
            parity = 0u;
            for (n = 32u; n != 0u; n--) {
                bit = swd_read_bit();
                parity += bit;
                val >>= 1;
                val |= (bit << 31);
            }
            bit = swd_read_bit();
            if (((parity ^ bit) & 1u) != 0u) {
                result = NYAUSB_CMSIS_DAP_ACK_ERROR;
            }
            if (data != NULL) {
                *data = val;
            }
            /* Post-read turnaround: keep SWDIO released for at least one full
             * clock cycle while the target lets go of the data line. */
            for (n = turnaround; n != 0u; n--) {
                swd_clock_cycle();
            }
            swdio_output_enable();
        } else {
            /* Write data phase: released turnaround clocks after ACK,
             * then 32 data bits + parity. */
            for (n = turnaround + 1u; n != 0u; n--) {
                swd_clock_cycle();
            }
            swdio_output_enable();
            val = (data != NULL) ? *data : 0u;
            parity = 0u;
            for (n = 32u; n != 0u; n--) {
                bit = val & 1u;
                swd_write_bit(bit);
                parity += bit;
                val >>= 1;
            }
            swd_write_bit(parity & 1u);
        }

        n = dap->transfer_idle_cycles;
        if (n == 0u) {
            n = 1u; /* at least one idle cycle keeps the target ready */
        }
        for (; n != 0u; n--) {
            swd_write_bit(0u);
        }
        gpio_set_level(PIN_SWDIO, 1);
        return result;
    }

    if (ack == NYAUSB_CMSIS_DAP_ACK_WAIT ||
        ack == NYAUSB_CMSIS_DAP_ACK_FAULT) {
        uint8_t result = (ack == NYAUSB_CMSIS_DAP_ACK_WAIT)
                             ? NYAUSB_CMSIS_DAP_ACK_WAIT
                             : NYAUSB_CMSIS_DAP_ACK_FAULT;
        if (data_phase && rnw) {
            for (n = 33u; n != 0u; n--) {
                (void)swd_read_bit();
            }
            for (n = turnaround; n != 0u; n--) {
                swd_clock_cycle();
            }
            swdio_output_enable();
        } else {
            for (n = 1u; n < turnaround; n++) {
                swd_clock_cycle();
            }
            swdio_output_enable();
            if (data_phase && !rnw) {
                for (n = turnaround; n != 0u; n--) {
                    swd_clock_cycle();
                }
                for (n = 33u; n != 0u; n--) {
                    swd_write_bit(0u);
                }
            }
        }
        gpio_set_level(PIN_SWDIO, 1);
        return result;
    }

    /* Protocol error: back off the data phase. */
    for (n = (turnaround - 1u) + 33u; n != 0u; n--) {
        swd_clock_cycle();
    }
    swdio_output_enable();
    gpio_set_level(PIN_SWDIO, 1);
    return NYAUSB_CMSIS_DAP_ACK_ERROR;
}

/* SWD bit-banging is timing critical: keep the scheduler from switching
 * tasks in the middle of a transaction. Interrupts stay enabled so the USB
 * controller ISR keeps servicing the bus. */
static void cb_swj_sequence(nyausb_cmsis_dap_t *dap, void *user,
                            uint32_t count, const uint8_t *data)
{
    vTaskSuspendAll();
    swj_sequence_impl(dap, user, count, data);
    (void)xTaskResumeAll();
}

static uint8_t cb_swd_transfer(nyausb_cmsis_dap_t *dap, void *user,
                               uint32_t request, uint32_t *data)
{
    uint8_t ack;

    vTaskSuspendAll();
    ack = swd_transfer_impl(dap, user, request, data);
    (void)xTaskResumeAll();
    return ack;
}

static void cb_delay_us(nyausb_cmsis_dap_t *dap, void *user, uint32_t us)
{
    (void)dap;
    (void)user;
    if (us != 0u) {
        esp_rom_delay_us(us);
    }
}

static void usb_task(void *arg)
{
    uint32_t spin = 0u;

    (void)arg;
    for (;;) {
        nyausb_task(&s_dev);
        spin++;
        if (spin >= 32u) {
            spin = 0u;
            vTaskDelay(1);
        }
    }
}

void app_main(void)
{
    nyausb_cmsis_dap_config_t dc;
    nyausb_cmsis_dap_callbacks_t cb;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    dap_io_init();

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x000Fu;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.max_power = 100u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb CMSIS-DAP");
    s_cfg.serial = rom_str("ESP32S3-DAP");

    memset(&dc, 0, sizeof(dc));
    dc.vendor = rom_str("nyausb");
    dc.product = rom_str("nyausb CMSIS-DAP");
    dc.serial = rom_str("ESP32S3-DAP");
    dc.fw_version = rom_str("1.0");
    dc.interface_string = rom_str("CMSIS-DAP");
    dc.interval = 1u;

    memset(&cb, 0, sizeof(cb));
    cb.connect = cb_connect;
    cb.set_pins = cb_set_pins;
    cb.set_clock = cb_set_clock;
    cb.swj_sequence = cb_swj_sequence;
    cb.swd_transfer = cb_swd_transfer;
    cb.delay_us = cb_delay_us;
    nyausb_cmsis_dap_init(&s_dap, NULL, &dc, &cb);
    functions[0] = &s_dap.function;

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
    ESP_LOGI(TAG, "nyausb CMSIS-DAP started (SWD: SWCLK=%d SWDIO=%d nRESET=%d, clock=%lu)",
             PIN_SWCLK, PIN_SWDIO, PIN_NRESET, (unsigned long)s_clock_hz);

    (void)xTaskCreate(usb_task, "nyausb", 4096, NULL, 10, NULL);
}
