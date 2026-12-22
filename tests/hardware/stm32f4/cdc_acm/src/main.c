/*
 * nyausb STM32F411 (OTG FS) CDC-ACM echo firmware.
 *
 * Board: STM32F411CEU6, HSE 25 MHz, SYSCLK 96 MHz, USB 48 MHz.
 * USB: PA11 (DM), PA12 (DP). VID:PID 1209:0001.
 * Any data received on CDC bulk OUT is echoed back on bulk IN.
 */
#include <string.h>

#include "stm32f4xx_hal.h"
#include "nyausb/nyausb.h"
#include "nyausb/cdc_acm.h"
#include "nyausb_backend_stm32f4.h"

static nyausb_cdc_acm_t s_cdc;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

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

static void error_loop(void)
{
    for (;;) {
    }
}

int main(void)
{
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    HAL_Init();
    if (!clock_init()) {
        error_loop();
    }

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0001u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.device_class = 0x02u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb CDC ACM");
    s_cfg.serial = rom_str("STM32F4-CDC");

    nyausb_cdc_acm_init(&s_cdc, NULL, NULL, NULL);
    functions[0] = &s_cdc.function;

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
        uint8_t buf[64];
        uint16_t n;
        uint16_t off = 0u;
        nyausb_task(&s_dev);
        n = nyausb_cdc_acm_read(&s_cdc, buf, (uint16_t)sizeof(buf));
        while (off < n) {
            uint16_t w = nyausb_cdc_acm_write(&s_cdc, buf + off,
                                              (uint16_t)(n - off));
            if (w == 0u) {
                break;
            }
            off = (uint16_t)(off + w);
        }
    }
}
