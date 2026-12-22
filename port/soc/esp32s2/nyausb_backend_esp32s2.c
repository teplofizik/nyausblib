/*
 * nyausb - ESP32-S2 SoC glue for the portable DWC2 controller core.
 *
 * Provides clocks/PHY (via the ESP-IDF usb_phy driver), PHY pull control,
 * interrupt wiring and critical sections. All DWC2 protocol logic lives in
 * port/controller/dwc2.
 */
#include <stdint.h>
#include <string.h>

#include "esp_err.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_private/usb_phy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "soc/interrupts.h"
#include "soc/usb_dwc_struct.h"

#include "nyausb_backend_esp32s2.h"

static const char *TAG = "nyausb_dwc2";

static nyausb_dwc2_t g_dwc;
static usb_phy_handle_t g_phy;
static intr_handle_t g_intr;
static portMUX_TYPE g_lock = portMUX_INITIALIZER_UNLOCKED;

static void esp32s2_enter_critical(void *ctx)
{
    (void)ctx;
    portENTER_CRITICAL(&g_lock);
}

static void esp32s2_exit_critical(void *ctx)
{
    (void)ctx;
    portEXIT_CRITICAL(&g_lock);
}

static void esp32s2_enter_critical_isr(void *ctx)
{
    (void)ctx;
    portENTER_CRITICAL_ISR(&g_lock);
}

static void esp32s2_exit_critical_isr(void *ctx)
{
    (void)ctx;
    portEXIT_CRITICAL_ISR(&g_lock);
}

static void IRAM_ATTR esp32s2_usb_isr(void *arg)
{
    (void)arg;
    nyausb_dwc2_isr(&g_dwc);
}

static nyausb_status_t esp32s2_hw_init(void *ctx)
{
    usb_phy_config_t phy_cfg;
    esp_err_t err;

    (void)ctx;
    memset(&phy_cfg, 0, sizeof(phy_cfg));
    phy_cfg.controller = USB_PHY_CTRL_OTG;
    phy_cfg.target = USB_PHY_TARGET_INT;
    phy_cfg.otg_mode = USB_OTG_MODE_DEVICE;
    phy_cfg.otg_speed = USB_PHY_SPEED_UNDEFINED;
    err = usb_new_phy(&phy_cfg, &g_phy);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "usb_new_phy failed: %d", (int)err);
        g_phy = NULL;
        return NYAUSB_ERR_IO;
    }

    err = esp_intr_alloc(ETS_USB_INTR_SOURCE, 0, esp32s2_usb_isr, NULL,
                         &g_intr);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_intr_alloc failed: %d", (int)err);
        (void)usb_del_phy(g_phy);
        g_phy = NULL;
        g_intr = NULL;
        return NYAUSB_ERR_IO;
    }

    ESP_LOGI(TAG, "DWC2 init: gsnpsid=%08lx ghwcfg2=%08lx ghwcfg3=%08lx "
                  "ghwcfg4=%08lx",
             (unsigned long)USB_DWC.gsnpsid_reg.val,
             (unsigned long)USB_DWC.ghwcfg2_reg.val,
             (unsigned long)USB_DWC.ghwcfg3_reg.val,
             (unsigned long)USB_DWC.ghwcfg4_reg.val);
    if (USB_DWC.ghwcfg3_reg.dfifodepth >= 160u) {
        g_dwc.port.fifo_total_words = (uint16_t)USB_DWC.ghwcfg3_reg.dfifodepth;
    }
    return NYAUSB_OK;
}

static void esp32s2_hw_deinit(void *ctx)
{
    (void)ctx;
    if (g_intr != NULL) {
        esp_intr_free(g_intr);
        g_intr = NULL;
    }
    if (g_phy != NULL) {
        (void)usb_del_phy(g_phy);
        g_phy = NULL;
    }
}

/*
 * Connect/disconnect is handled by DWC2 DCTL.SDIS. Do not override the
 * USB_WRAP pad pull settings here: usb_new_phy() already configures the
 * internal PHY pads.
 */

static void esp32s2_port_fill(nyausb_dwc2_port_t *port)
{
    port->ctx = NULL;
    port->base = (uintptr_t)&USB_DWC;
    port->fifo_total_words = 200u; /* refined from GHWCFG3.dfifodepth in hw_init */
    port->rx_fifo_words = 80u;
    port->tx_fifo_words = 16u;
    port->trdt = 5u;
    port->has_gdfifocfg = 1u;
    port->hw_init = esp32s2_hw_init;
    port->hw_deinit = esp32s2_hw_deinit;
    port->hw_connect = NULL;
    port->enter_critical = esp32s2_enter_critical;
    port->exit_critical = esp32s2_exit_critical;
    port->enter_critical_isr = esp32s2_enter_critical_isr;
    port->exit_critical_isr = esp32s2_exit_critical_isr;
}

nyausb_backend_t nyausb_backend_esp32s2(void)
{
    esp32s2_port_fill(&g_dwc.port);
    return nyausb_dwc2_backend(&g_dwc);
}

void nyausb_backend_esp32s2_get_debug(nyausb_backend_esp32s2_debug_t *out)
{
    nyausb_dwc2_get_debug(&g_dwc, out);
}
