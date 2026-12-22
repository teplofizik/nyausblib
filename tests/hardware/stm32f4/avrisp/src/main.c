/*
 * nyausb STM32F411 (OTG FS) AVRISP mkII (V2 protocol) smoke firmware.
 *
 * Board: STM32F411CEU6, HSE 25 MHz, SYSCLK 96 MHz, USB 48 MHz.
 * VID:PID 1209:0007, vendor-specific interface. The ISP callbacks emulate a
 * small AVR target on SPI: signature 1E 95 0F, 2 KiB flash, 256 B EEPROM,
 * chip erase, page commit and busy polling, so host tools (avrdude or a V2
 * script) can exercise the protocol without real AVR hardware.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "stm32f4xx_hal.h"
#include "nyausb/nyausb.h"
#include "nyausb_backend_stm32f4.h"

#define SIM_FLASH_SIZE 2048u
#define SIM_EEPROM_SIZE 256u

typedef struct isp_sim {
    uint8_t flash[SIM_FLASH_SIZE];
    uint8_t eeprom[SIM_EEPROM_SIZE];
    uint8_t seq[4];
    uint8_t seq_len;
    uint8_t ext;
    uint8_t busy_polls;
} isp_sim_t;

static isp_sim_t s_sim;
static nyausb_avrisp_t s_avr;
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

static uint8_t sim_handle(isp_sim_t *s, const uint8_t *q)
{
    uint16_t addr;
    uint32_t idx;

    /* Classic AVR ISP: READ SIGNATURE 0x30 0x00 <addr> 0x00. */
    if (q[0] == 0x30u && q[1] == 0x00u) {
        switch (q[2]) {
        case 0x00u:
            return 0x1Eu;
        case 0x01u:
            return 0x95u;
        case 0x02u:
            return 0x0Fu;
        default:
            return 0x00u;
        }
    }
    /* CHIP ERASE 0xAC 0x80 0x00 0x00. */
    if (q[0] == 0xACu && q[1] == 0x80u) {
        memset(s->flash, 0xFF, sizeof(s->flash));
        memset(s->eeprom, 0xFF, sizeof(s->eeprom));
        return 0x00u;
    }
    /* READ CALIBRATION / OSCCAL 0x38 0x00 0x00 0x00. */
    if (q[0] == 0x38u && q[1] == 0x00u) {
        return 0x80u;
    }
    /* READ FUSE / LOCK: low 50 00, high 58 08, ext 50 08, lock 58 00. */
    if (q[0] == 0x50u && q[1] == 0x00u) {
        return 0xFFu;
    }
    if (q[0] == 0x58u && q[1] == 0x08u) {
        return 0xDAu;
    }
    if (q[0] == 0x50u && q[1] == 0x08u) {
        return 0xFDu;
    }
    if (q[0] == 0x58u && q[1] == 0x00u) {
        return 0xFFu;
    }
    if (q[0] == 0x4Du) {
        s->ext = q[2];
        return 0x00u;
    }
    if (q[0] == 0x40u || q[0] == 0x48u) {
        addr = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        idx = ((uint32_t)s->ext << 16) + (uint32_t)addr;
        idx = idx * 2u + ((q[0] & 0x08u) ? 1u : 0u);
        if (idx < (uint32_t)SIM_FLASH_SIZE) {
            s->flash[idx] = q[3];
        }
        return 0x00u;
    }
    if (q[0] == 0x20u || q[0] == 0x28u) {
        addr = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        idx = ((uint32_t)s->ext << 16) + (uint32_t)addr;
        idx = idx * 2u + ((q[0] & 0x08u) ? 1u : 0u);
        return (idx < (uint32_t)SIM_FLASH_SIZE) ? s->flash[idx] : 0xFFu;
    }
    if (q[0] == 0x4Cu) {
        return 0x00u;
    }
    if (q[0] == 0xC0u) {
        addr = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        if ((uint32_t)addr < (uint32_t)SIM_EEPROM_SIZE) {
            s->eeprom[addr] = q[3];
        }
        return 0x00u;
    }
    if (q[0] == 0xA0u) {
        addr = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        return ((uint32_t)addr < (uint32_t)SIM_EEPROM_SIZE) ?
               s->eeprom[addr] : 0xFFu;
    }
    if (q[0] == 0xF0u) {
        if (s->busy_polls > 0u) {
            s->busy_polls--;
            return 0x01u;
        }
        return 0x00u;
    }
    return 0x00u;
}

static uint8_t sim_transfer(void *user, uint8_t out)
{
    isp_sim_t *s = (isp_sim_t *)user;
    uint8_t q[4];
    uint8_t resp = 0x00u;

    s->seq[s->seq_len++] = out;
    if (s->seq_len == 3u && s->seq[0] == 0xACu && s->seq[1] == 0x53u &&
        s->seq[2] == 0x00u) {
        resp = 0x53u; /* Enter Programming Mode acknowledge (3rd byte). */
    }
    if (s->seq_len == 4u) {
        memcpy(q, s->seq, sizeof(q));
        s->seq_len = 0u;
        resp = sim_handle(s, q);
    }
    return resp;
}

static void sim_reset(void *user, bool asserted, uint8_t polarity)
{
    (void)user;
    (void)asserted;
    (void)polarity;
}

static void sim_sck(void *user, uint8_t duration)
{
    (void)user;
    (void)duration;
}

static void sim_enable(void *user, bool enabled)
{
    (void)user;
    (void)enabled;
}

static void sim_delay(void *user, uint16_t ms)
{
    (void)user;
    (void)ms;
}

static void error_loop(void)
{
    for (;;) {
    }
}

int main(void)
{
    nyausb_avrisp_config_t ac;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    HAL_Init();
    if (!clock_init()) {
        error_loop();
    }

    memset(&s_sim, 0, sizeof(s_sim));
    memset(s_sim.flash, 0xFF, sizeof(s_sim.flash));
    memset(s_sim.eeprom, 0xFF, sizeof(s_sim.eeprom));

    nyausb_avrisp_config_defaults(&ac);
    nyausb_avrisp_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.transfer = sim_transfer;
    cb.set_reset = sim_reset;
    cb.set_sck = sim_sck;
    cb.enable = sim_enable;
    cb.delay_ms = sim_delay;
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
    ac.poll_limit = 8u;
    nyausb_avrisp_init(&s_avr, &s_sim, &ac, &cb);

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
    s_cfg.serial = rom_str("STM32F4-AVRISP");

    functions[0] = &s_avr.function;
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
    }
}
