/*
 * nyausb STM32F411 (OTG FS) USB-MIDI loopback smoke firmware.
 *
 * Board: STM32F411CEU6, HSE 25 MHz, SYSCLK 96 MHz, USB 48 MHz.
 * VID:PID 1209:0006. One MIDIStreaming interface with embedded IN/OUT jacks;
 * 64-byte bulk endpoints carrying 4-byte USB-MIDI event packets. Every bulk
 * OUT packet is echoed back as a bulk IN packet.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "stm32f4xx_hal.h"
#include "nyausb/nyausb.h"
#include "nyausb_backend_stm32f4.h"

static nyausb_midi_t s_midi;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static volatile uint8_t s_pending;
static uint8_t s_pending_buf[NYAUSB_MIDI_PACKET_SIZE];
static uint16_t s_pending_len;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static bool clock_init(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState = RCC_HSE_ON;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM = 25;
    osc.PLL.PLLN = 384;
    osc.PLL.PLLP = RCC_PLLP_DIV4;
    osc.PLL.PLLQ = 8;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        return false;
    }

    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                    RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV2;
    clk.APB2CLKDivider = RCC_HCLK_DIV1;
    return HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_3) == HAL_OK;
}

void SysTick_Handler(void)
{
    HAL_IncTick();
}

static void cb_in_done(nyausb_midi_t *midi, void *user, nyausb_status_t status,
                       uint16_t transferred)
{
    (void)midi;
    (void)user;
    (void)status;
    (void)transferred;
}

static void cb_out_ready(nyausb_midi_t *midi, void *user, const uint8_t *data,
                         uint16_t len)
{
    (void)midi;
    (void)user;
    if (data == NULL || len == 0u || len > (uint16_t)sizeof(s_pending_buf) ||
        (len % NYAUSB_MIDI_EVENT_SIZE) != 0u) {
        return;
    }
    memcpy(s_pending_buf, data, len);
    s_pending_len = len;
    s_pending = 1u;
}

static void error_loop(void)
{
    for (;;) {
    }
}

int main(void)
{
    nyausb_midi_config_t mc;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    HAL_Init();
    if (!clock_init()) {
        error_loop();
    }

    memset(&mc, 0, sizeof(mc));
    mc.interface_string = rom_str("MIDI");
    nyausb_midi_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.in_done = cb_in_done;
    cb.out_ready = cb_out_ready;
    nyausb_midi_init(&s_midi, NULL, &mc, &cb);

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0006u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.device_class = 0x00u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb MIDI");
    s_cfg.serial = rom_str("STM32F4-MIDI");

    functions[0] = &s_midi.function;
    s_backend = nyausb_backend_stm32f4();
    status = nyausb_init(&s_dev, &s_backend, &s_cfg, functions, 1u);
    if (status != NYAUSB_OK) {
        error_loop();
    }
    status = nyausb_set_connected(&s_dev, true);
    if (status != NYAUSB_OK) {
        error_loop();
    }

    for (;;) {
        nyausb_task(&s_dev);
        if (s_pending != 0u && !nyausb_midi_in_busy(&s_midi) &&
            nyausb_midi_is_configured(&s_midi)) {
            uint8_t data[NYAUSB_MIDI_PACKET_SIZE];
            uint16_t len = s_pending_len;
            memcpy(data, s_pending_buf, len);
            s_pending = 0u;
            (void)nyausb_midi_write(&s_midi, data, len);
        }
    }
}
