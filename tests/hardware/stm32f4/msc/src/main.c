/*
 * nyausb STM32F411 (OTG FS) Mass Storage smoke firmware.
 *
 * Board: STM32F411CEU6, HSE 25 MHz, SYSCLK 96 MHz, USB 48 MHz.
 * VID:PID 1209:0005. One Bulk-Only Transport MSC interface backed by a
 * 16-sector RAM disk (512 bytes per sector). Initial contents are a
 * deterministic byte pattern; writes update the RAM disk.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "stm32f4xx_hal.h"
#include "nyausb/nyausb.h"
#include "nyausb_backend_stm32f4.h"

#define DISK_BLOCKS 16u
#define DISK_BLOCK_SIZE 512u

static uint8_t s_disk[DISK_BLOCKS][DISK_BLOCK_SIZE];

static nyausb_msc_t s_msc;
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

static bool disk_ready(void *user)
{
    (void)user;
    return true;
}

static bool disk_read(void *user, uint32_t lba, uint16_t offset, void *buf,
                      uint16_t len)
{
    (void)user;
    if (buf == NULL || lba >= DISK_BLOCKS ||
        (uint32_t)offset + (uint32_t)len > DISK_BLOCK_SIZE) {
        return false;
    }
    memcpy(buf, &s_disk[lba][offset], len);
    return true;
}

static bool disk_write(void *user, uint32_t lba, uint16_t offset,
                       const void *buf, uint16_t len)
{
    (void)user;
    if (buf == NULL || lba >= DISK_BLOCKS ||
        (uint32_t)offset + (uint32_t)len > DISK_BLOCK_SIZE) {
        return false;
    }
    memcpy(&s_disk[lba][offset], buf, len);
    return true;
}

static void disk_flush(void *user)
{
    (void)user;
}

static void error_loop(void)
{
    for (;;) {
    }
}

int main(void)
{
    nyausb_msc_config_t mc;
    nyausb_function_t *functions[1];
    nyausb_status_t status;
    uint32_t lba;
    uint32_t i;

    HAL_Init();
    if (!clock_init()) {
        error_loop();
    }

    for (lba = 0u; lba < DISK_BLOCKS; lba++) {
        for (i = 0u; i < DISK_BLOCK_SIZE; i++) {
            s_disk[lba][i] = (uint8_t)((lba * 37u + i) & 0xFFu);
        }
    }

    memset(&mc, 0, sizeof(mc));
    mc.block_count = DISK_BLOCKS;
    mc.block_size = (uint16_t)DISK_BLOCK_SIZE;
    mc.vendor = rom_str("nyausb");
    mc.product = rom_str("RAMDisk 16x512");
    mc.revision = rom_str("1.0");
    mc.interface_string = rom_str("MSC");
    nyausb_msc_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.ready = disk_ready;
    cb.read = disk_read;
    cb.write = disk_write;
    cb.flush = disk_flush;
    nyausb_msc_init(&s_msc, NULL, &mc, &cb);

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0005u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb MSC");
    s_cfg.serial = rom_str("STM32F4-MSC");

    functions[0] = &s_msc.function;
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
        /* Without a 1 ms tick this STM32F4 MSC firmware stalls after the
         * first 64-byte IN packet of the first READ(10) until a USB reset. */
        HAL_Delay(1);
    }
}
