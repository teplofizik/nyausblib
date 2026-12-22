/*
 * nyausb STM32F411 USB Audio UAC1 firmware for the SATEL audio board.
 *
 * Hardware:
 *   I2S2 -> PCM5102A DAC: PB12 WS, PB13 CK, PB15 SD, PB8 MUTE (high = unmute)
 *   I2S1 <- microphone:    PA4 WS, PA5 CK, PA7 SD
 *   USB OTG FS: PA11 DM, PA12 DP
 *   HSE 25 MHz, SYSCLK 96 MHz, PLLI2S 384/25/5 -> 76.8 MHz (exact 48 kHz).
 *
 * USB: 1209:0009, UAC1 speaker (stereo 48 kHz S16) + microphone (stereo 48 kHz S16).
 */
#include <stdint.h>
#include <string.h>

#include "stm32f4xx_hal.h"
#include "nyausb/nyausb.h"
#include "nyausb_backend_stm32f4.h"

static nyausb_audio_t s_audio;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static I2S_HandleTypeDef s_i2s_tx; /* SPI2 -> DAC */
static I2S_HandleTypeDef s_i2s_rx; /* SPI1 <- mic */
static DMA_HandleTypeDef s_dma_tx;
static DMA_HandleTypeDef s_dma_rx;

/* 1 ms stereo packet: 48 frames * 2 channels = 96 int16 = 192 bytes. */
#define FRAMES_PER_MS 48u
#define SAMPLES_PER_MS (FRAMES_PER_MS * 2u)

/* I2S 24-bit-in-32-bit format: 4 halfwords per stereo frame, 192 per 1 ms. */
#define I2S_HW_PER_MS (FRAMES_PER_MS * 4u)

#define PLAY_Q_SLOTS 8u
#define PLAY_HIGH_WATER 6u
#define CAP_Q_SLOTS 8u

static int16_t s_play_q[PLAY_Q_SLOTS][SAMPLES_PER_MS];
static uint8_t s_play_q_len[PLAY_Q_SLOTS]; /* number of int16 samples */
static uint8_t s_play_head;
static uint8_t s_play_tail;
static uint8_t s_play_count;

static uint16_t s_tx_dma[2][I2S_HW_PER_MS];
static uint16_t s_last_tx_half[I2S_HW_PER_MS];
static uint8_t s_have_last_tx;
static volatile uint8_t s_tx_half_flag;
static volatile uint8_t s_tx_full_flag;

static uint16_t s_rx_dma[2][I2S_HW_PER_MS];
static volatile uint8_t s_rx_half_flag;
static volatile uint8_t s_rx_full_flag;

static int16_t s_cap_q[CAP_Q_SLOTS][SAMPLES_PER_MS];
static uint8_t s_cap_head;
static uint8_t s_cap_tail;
static uint8_t s_cap_count;
static int16_t s_last_cap[SAMPLES_PER_MS];
static uint8_t s_have_last_cap;

static uint8_t s_play_mute;
static uint8_t s_vol_db;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

void SysTick_Handler(void)
{
    HAL_IncTick();
}

void Error_Handler(void)
{
    for (;;) {
    }
}

/* ------------------------------------------------------------------------- */
/* Clocks                                                                    */
/* ------------------------------------------------------------------------- */

static bool clock_init(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};
    RCC_PeriphCLKInitTypeDef periph = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState = RCC_HSE_ON;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM = 25;
    osc.PLL.PLLN = 384;
    osc.PLL.PLLP = RCC_PLLP_DIV4; /* SYSCLK 96 MHz */
    osc.PLL.PLLQ = 8;             /* USB 48 MHz */
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        return false;
    }

    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                    RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV2;
    clk.APB2CLKDivider = RCC_HCLK_DIV1;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_3) != HAL_OK) {
        return false;
    }

    /* PLLI2S: 25/25 * 384 / 5 = 76.8 MHz -> exact 48 kHz in 32-bit frames. */
    periph.PeriphClockSelection = RCC_PERIPHCLK_I2S;
    periph.PLLI2S.PLLI2SM = 25;
    periph.PLLI2S.PLLI2SN = 384;
    periph.PLLI2S.PLLI2SR = 5;
    return HAL_RCCEx_PeriphCLKConfig(&periph) == HAL_OK;
}

/* ------------------------------------------------------------------------- */
/* I2S + DMA                                                                 */
/* ------------------------------------------------------------------------- */

void HAL_I2S_MspInit(I2S_HandleTypeDef *hi2s)
{
    GPIO_InitTypeDef gpio = {0};

    if (hi2s->Instance == SPI2) {
        __HAL_RCC_SPI2_CLK_ENABLE();
        __HAL_RCC_GPIOB_CLK_ENABLE();

        gpio.Pin = GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_15;
        gpio.Mode = GPIO_MODE_AF_PP;
        gpio.Pull = GPIO_NOPULL;
        gpio.Speed = GPIO_SPEED_FREQ_HIGH;
        gpio.Alternate = GPIO_AF5_SPI2;
        HAL_GPIO_Init(GPIOB, &gpio);

        gpio.Pin = GPIO_PIN_8; /* PCM5102A mute: high = unmuted */
        gpio.Mode = GPIO_MODE_OUTPUT_PP;
        gpio.Pull = GPIO_NOPULL;
        gpio.Speed = GPIO_SPEED_FREQ_LOW;
        gpio.Alternate = 0;
        HAL_GPIO_Init(GPIOB, &gpio);
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_8, GPIO_PIN_SET);

        __HAL_RCC_DMA1_CLK_ENABLE();
        s_dma_tx.Instance = DMA1_Stream4;
        s_dma_tx.Init.Channel = DMA_CHANNEL_0;
        s_dma_tx.Init.Direction = DMA_MEMORY_TO_PERIPH;
        s_dma_tx.Init.PeriphInc = DMA_PINC_DISABLE;
        s_dma_tx.Init.MemInc = DMA_MINC_ENABLE;
        s_dma_tx.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
        s_dma_tx.Init.MemDataAlignment = DMA_MDATAALIGN_HALFWORD;
        s_dma_tx.Init.Mode = DMA_CIRCULAR;
        s_dma_tx.Init.Priority = DMA_PRIORITY_HIGH;
        s_dma_tx.Init.FIFOMode = DMA_FIFOMODE_ENABLE;
        s_dma_tx.Init.FIFOThreshold = DMA_FIFO_THRESHOLD_FULL;
        s_dma_tx.Init.MemBurst = DMA_MBURST_SINGLE;
        s_dma_tx.Init.PeriphBurst = DMA_PBURST_SINGLE;
        __HAL_LINKDMA(hi2s, hdmatx, s_dma_tx);
        (void)HAL_DMA_DeInit(&s_dma_tx);
        if (HAL_DMA_Init(&s_dma_tx) != HAL_OK) {
            Error_Handler();
        }
        HAL_NVIC_SetPriority(DMA1_Stream4_IRQn, 5, 0);
        HAL_NVIC_EnableIRQ(DMA1_Stream4_IRQn);
    } else if (hi2s->Instance == SPI1) {
        __HAL_RCC_SPI1_CLK_ENABLE();
        __HAL_RCC_GPIOA_CLK_ENABLE();

        gpio.Pin = GPIO_PIN_4 | GPIO_PIN_5 | GPIO_PIN_7;
        gpio.Mode = GPIO_MODE_AF_PP;
        gpio.Pull = GPIO_NOPULL;
        gpio.Speed = GPIO_SPEED_FREQ_LOW;
        gpio.Alternate = GPIO_AF5_SPI1;
        HAL_GPIO_Init(GPIOA, &gpio);

        __HAL_RCC_DMA2_CLK_ENABLE();
        s_dma_rx.Instance = DMA2_Stream0;
        s_dma_rx.Init.Channel = DMA_CHANNEL_3;
        s_dma_rx.Init.Direction = DMA_PERIPH_TO_MEMORY;
        s_dma_rx.Init.PeriphInc = DMA_PINC_DISABLE;
        s_dma_rx.Init.MemInc = DMA_MINC_ENABLE;
        s_dma_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
        s_dma_rx.Init.MemDataAlignment = DMA_MDATAALIGN_HALFWORD;
        s_dma_rx.Init.Mode = DMA_CIRCULAR;
        s_dma_rx.Init.Priority = DMA_PRIORITY_HIGH;
        s_dma_rx.Init.FIFOMode = DMA_FIFOMODE_DISABLE;
        __HAL_LINKDMA(hi2s, hdmarx, s_dma_rx);
        (void)HAL_DMA_DeInit(&s_dma_rx);
        if (HAL_DMA_Init(&s_dma_rx) != HAL_OK) {
            Error_Handler();
        }
        HAL_NVIC_SetPriority(DMA2_Stream0_IRQn, 5, 0);
        HAL_NVIC_EnableIRQ(DMA2_Stream0_IRQn);
    }
}

static bool i2s_init(void)
{
    s_i2s_tx.Instance = SPI2;
    s_i2s_tx.Init.Mode = I2S_MODE_MASTER_TX;
    s_i2s_tx.Init.Standard = I2S_STANDARD_PHILIPS;
    s_i2s_tx.Init.DataFormat = I2S_DATAFORMAT_24B;
    s_i2s_tx.Init.MCLKOutput = I2S_MCLKOUTPUT_DISABLE;
    s_i2s_tx.Init.AudioFreq = I2S_AUDIOFREQ_48K;
    s_i2s_tx.Init.CPOL = I2S_CPOL_LOW;
    s_i2s_tx.Init.ClockSource = I2S_CLOCK_PLL;
    s_i2s_tx.Init.FullDuplexMode = I2S_FULLDUPLEXMODE_DISABLE;
    if (HAL_I2S_Init(&s_i2s_tx) != HAL_OK) {
        return false;
    }

    s_i2s_rx.Instance = SPI1;
    s_i2s_rx.Init.Mode = I2S_MODE_MASTER_RX;
    s_i2s_rx.Init.Standard = I2S_STANDARD_PHILIPS;
    s_i2s_rx.Init.DataFormat = I2S_DATAFORMAT_24B;
    s_i2s_rx.Init.MCLKOutput = I2S_MCLKOUTPUT_DISABLE;
    s_i2s_rx.Init.AudioFreq = I2S_AUDIOFREQ_48K;
    s_i2s_rx.Init.CPOL = I2S_CPOL_LOW;
    s_i2s_rx.Init.ClockSource = I2S_CLOCK_PLL;
    s_i2s_rx.Init.FullDuplexMode = I2S_FULLDUPLEXMODE_DISABLE;
    if (HAL_I2S_Init(&s_i2s_rx) != HAL_OK) {
        return false;
    }
    return true;
}

void DMA1_Stream4_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&s_dma_tx);
}

void DMA2_Stream0_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&s_dma_rx);
}

void HAL_I2S_TxHalfCpltCallback(I2S_HandleTypeDef *hi2s)
{
    if (hi2s->Instance == SPI2) {
        s_tx_half_flag = 1u;
    }
}

void HAL_I2S_TxCpltCallback(I2S_HandleTypeDef *hi2s)
{
    if (hi2s->Instance == SPI2) {
        s_tx_full_flag = 1u;
    }
}

void HAL_I2S_RxHalfCpltCallback(I2S_HandleTypeDef *hi2s)
{
    if (hi2s->Instance == SPI1) {
        s_rx_half_flag = 1u;
    }
}

void HAL_I2S_RxCpltCallback(I2S_HandleTypeDef *hi2s)
{
    if (hi2s->Instance == SPI1) {
        s_rx_full_flag = 1u;
    }
}

void HAL_I2S_ErrorCallback(I2S_HandleTypeDef *hi2s)
{
    (void)hi2s;
}

/* ------------------------------------------------------------------------- */
/* Audio data path                                                           */
/* ------------------------------------------------------------------------- */

static int16_t scale_sample(int16_t s)
{
    int32_t v;
    uint8_t db;
    uint8_t sh;

    if (s_play_mute != 0u) {
        return 0;
    }
    v = (int32_t)s;
    db = s_vol_db;
    sh = (uint8_t)(db / 6u);
    if (sh > 13u) {
        sh = 13u;
    }
    if (sh > 0u) {
        v >>= sh;
        db = (uint8_t)(db - (uint8_t)(sh * 6u));
    }
    if (db >= 3u) {
        v = (v * 181) >> 8; /* ~3 dB extra attenuation */
    }
    return (int16_t)v;
}

static void fill_tx_half(uint16_t *dst)
{
    if (s_play_count > 0u) {
        uint8_t idx = s_play_tail;
        uint16_t samples = s_play_q_len[idx];
        uint16_t frames = (uint16_t)(samples / 2u);
        uint16_t i;
        uint16_t last_l = 0x0000u;
        uint16_t last_r = 0x0000u;

        if (frames > FRAMES_PER_MS) {
            frames = FRAMES_PER_MS;
        }
        for (i = 0u; i < frames; i++) {
            int16_t l = s_play_q[idx][2u * i];
            int16_t r = s_play_q[idx][2u * i + 1u];
            last_l = (uint16_t)scale_sample(l);
            last_r = (uint16_t)scale_sample(r);
            dst[4u * i] = last_l;
            dst[4u * i + 1u] = 0u;
            dst[4u * i + 2u] = last_r;
            dst[4u * i + 3u] = 0u;
        }
        for (i = frames; i < FRAMES_PER_MS; i++) {
            dst[4u * i] = last_l;
            dst[4u * i + 1u] = 0u;
            dst[4u * i + 2u] = last_r;
            dst[4u * i + 3u] = 0u;
        }
        s_play_tail = (uint8_t)((idx + 1u) % PLAY_Q_SLOTS);
        s_play_count--;
    } else if (s_have_last_tx != 0u) {
        memcpy(dst, s_last_tx_half, sizeof(s_last_tx_half));
    } else {
        memset(dst, 0, sizeof(s_last_tx_half));
    }
    memcpy(s_last_tx_half, dst, sizeof(s_last_tx_half));
    s_have_last_tx = 1u;
}

static void service_rx_half(const uint16_t *src)
{
    int16_t tmp[SAMPLES_PER_MS];
    uint16_t i;

    for (i = 0u; i < FRAMES_PER_MS; i++) {
        /* INMP441 24-bit sample: take top 16 bits and add ~30 dB gain. */
        int32_t l = (int32_t)(int16_t)src[4u * i] * 32;
        int32_t r = (int32_t)(int16_t)src[4u * i + 2u] * 32;
        if (l > 32767) {
            l = 32767;
        } else if (l < -32768) {
            l = -32768;
        }
        if (r > 32767) {
            r = 32767;
        } else if (r < -32768) {
            r = -32768;
        }
        tmp[2u * i] = (int16_t)l;
        tmp[2u * i + 1u] = (int16_t)r;
    }
    if (s_cap_count >= CAP_Q_SLOTS) {
        s_cap_tail = (uint8_t)((s_cap_tail + 1u) % CAP_Q_SLOTS);
        s_cap_count--;
    }
    memcpy(s_cap_q[s_cap_head], tmp, sizeof(tmp));
    s_cap_head = (uint8_t)((s_cap_head + 1u) % CAP_Q_SLOTS);
    s_cap_count++;
}

static void service_audio(void)
{
    if (s_tx_half_flag != 0u) {
        s_tx_half_flag = 0u;
        fill_tx_half(s_tx_dma[0]);
    }
    if (s_tx_full_flag != 0u) {
        s_tx_full_flag = 0u;
        fill_tx_half(s_tx_dma[1]);
    }
    if (s_rx_half_flag != 0u) {
        s_rx_half_flag = 0u;
        service_rx_half(s_rx_dma[0]);
    }
    if (s_rx_full_flag != 0u) {
        s_rx_full_flag = 0u;
        service_rx_half(s_rx_dma[1]);
    }
}

/* ------------------------------------------------------------------------- */
/* nyausb Audio callbacks                                                    */
/* ------------------------------------------------------------------------- */

static void cb_playback(nyausb_audio_t *audio, void *user,
                        const uint8_t *data, uint16_t len)
{
    uint16_t copy_len;
    (void)audio;
    (void)user;

    if (len == 0u || s_play_count >= PLAY_Q_SLOTS) {
        return;
    }
    copy_len = len;
    if (copy_len > 192u) {
        return;
    }
    if (copy_len == 192u && s_play_count >= PLAY_HIGH_WATER) {
        /* Near overflow: drop one stereo frame to follow the I2S clock. */
        data += 4u;
        copy_len = 188u;
    }
    copy_len = (uint16_t)(copy_len & ~3u);
    if (copy_len == 0u) {
        return;
    }
    memcpy(s_play_q[s_play_head], data, copy_len);
    s_play_q_len[s_play_head] = (uint8_t)(copy_len / 2u);
    s_play_head = (uint8_t)((s_play_head + 1u) % PLAY_Q_SLOTS);
    s_play_count++;
}

static uint16_t cb_capture(nyausb_audio_t *audio, void *user,
                           uint8_t *data, uint16_t max_len)
{
    (void)audio;
    (void)user;
    if (max_len < 192u) {
        return 0u;
    }
    if (s_cap_count > 0u) {
        memcpy(data, s_cap_q[s_cap_tail], 192u);
        memcpy(s_last_cap, s_cap_q[s_cap_tail], 192u);
        s_have_last_cap = 1u;
        s_cap_tail = (uint8_t)((s_cap_tail + 1u) % CAP_Q_SLOTS);
        s_cap_count--;
        return 192u;
    }
    if (s_have_last_cap != 0u) {
        memcpy(data, s_last_cap, 192u);
        return 192u;
    }
    return 0u;
}

static void cb_control(nyausb_audio_t *audio, void *user, bool capture_path,
                       uint8_t mute, int16_t volume)
{
    (void)audio;
    (void)user;
    if (capture_path) {
        return;
    }
    s_play_mute = (mute != 0u) ? 1u : 0u;
    /*
     * Windows maps the UAC slider to [-127..+127] dB (1/256 dB). Compress
     * the whole slider into attenuation 0..80 dB so 0..100% of the slider
     * changes the volume linearly.
     */
    {
        int32_t span = 32512 - (int32_t)volume;
        int32_t db;
        if (span < 0) {
            span = 0;
        } else if (span > 65024) {
            span = 65024;
        }
        db = (span * 80) / 65024;
        s_vol_db = (uint8_t)db;
    }
}

/* ------------------------------------------------------------------------- */
/* Main                                                                      */
/* ------------------------------------------------------------------------- */

int main(void)
{
    nyausb_audio_config_t ac;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    HAL_Init();
    if (!clock_init()) {
        Error_Handler();
    }

    if (!i2s_init()) {
        Error_Handler();
    }

    memset(s_tx_dma, 0, sizeof(s_tx_dma));
    memset(s_last_tx_half, 0, sizeof(s_last_tx_half));
    if (HAL_I2S_Transmit_DMA(&s_i2s_tx, (uint16_t *)s_tx_dma, 192u) != HAL_OK) {
        Error_Handler();
    }
    if (HAL_I2S_Receive_DMA(&s_i2s_rx, (uint16_t *)s_rx_dma, 192u) != HAL_OK) {
        Error_Handler();
    }

    nyausb_audio_config_defaults(&ac);
    ac.interface_string = rom_str("Audio");
    ac.playback_string = rom_str("Speakers");
    ac.capture_string = rom_str("Microphone");
    ac.playback = 1u;
    ac.capture = 1u;
    ac.playback_channels = 2u;
    ac.capture_channels = 2u;
    ac.sample_rate = 48000u;
    nyausb_audio_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.playback = cb_playback;
    cb.capture = cb_capture;
    cb.control_changed = cb_control;
    nyausb_audio_init(&s_audio, NULL, &ac, &cb);
    s_audio.play_volume = 0; /* middle of UAC volume range */
    s_vol_db = 40u;          /* ~-40 dB attenuation until host sets volume */
    functions[0] = &s_audio.function;

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0009u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb Audio STM32");
    s_cfg.serial = rom_str("STM32F4-AUDIO");

    s_backend = nyausb_backend_stm32f4();
    status = nyausb_init(&s_dev, &s_backend, &s_cfg, functions, 1u);
    if (status != NYAUSB_OK) {
        Error_Handler();
    }
    status = nyausb_set_connected(&s_dev, true);
    if (status != NYAUSB_OK) {
        Error_Handler();
    }

    for (;;) {
        nyausb_task(&s_dev);
        service_audio();
    }
}
