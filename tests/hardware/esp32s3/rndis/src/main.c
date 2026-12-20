/*
 * nyausb ESP32-S3 RNDIS smoke firmware.
 *
 * USB: 1209:000B "nyausb RNDIS". The RNDIS network interface is exposed to
 * lwIP as a custom esp_netif with a built-in DHCP server (192.168.4.1/24);
 * a Windows host gets an IP over DHCP and can ping 192.168.4.1.
 */
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_defaults.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nyausb/nyausb.h"
#include "nyausb_backend_esp32s3.h"

static const char *TAG = "nyausb_rndis";

static nyausb_rndis_t s_rndis;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

typedef struct rndis_netif_driver {
    esp_netif_driver_base_t base;
} rndis_netif_driver_t;

static rndis_netif_driver_t s_driver;
static esp_netif_t *s_netif;
static esp_netif_ip_info_t s_ip_info;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

/* lwIP -> USB (ESP-IDF calls this with a linear Ethernet frame). */
static esp_err_t rndis_transmit(void *h, void *buffer, size_t len)
{
    nyausb_status_t status;
    (void)h;
    if (buffer == NULL || len < 14u || len > (size_t)NYAUSB_RNDIS_FRAME_MAX) {
        return ESP_FAIL;
    }
    status = nyausb_rndis_send(&s_rndis, buffer, (uint16_t)len);
    return (status == NYAUSB_OK) ? ESP_OK : ESP_FAIL;
}

static void rndis_free_rx(void *h, void *buffer)
{
    (void)h;
    free(buffer);
}

static esp_err_t rndis_post_attach(esp_netif_t *netif, void *h)
{
    rndis_netif_driver_t *drv = (rndis_netif_driver_t *)h;
    esp_netif_driver_ifconfig_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    drv->base.netif = netif;
    cfg.handle = drv;
    cfg.transmit = rndis_transmit;
    cfg.driver_free_rx_buffer = rndis_free_rx;
    return esp_netif_set_driver_config(netif, &cfg);
}

/* USB -> lwIP. Copy the frame because frame_rx data is only valid during the call. */
static void cb_frame_rx(nyausb_rndis_t *rndis, void *user,
                        const uint8_t *frame, uint16_t len)
{
    uint8_t *buf;
    (void)rndis;
    (void)user;
    buf = (uint8_t *)malloc(len);
    if (buf == NULL) {
        return;
    }
    memcpy(buf, frame, len);
    if (esp_netif_receive(s_netif, buf, len, NULL) != ESP_OK) {
        free(buf);
    }
}

static void setup_netif(void)
{
    esp_netif_config_t cfg;
    esp_netif_inherent_config_t base = ESP_NETIF_INHERENT_DEFAULT_WIFI_AP();
    esp_err_t err;

    s_ip_info.ip.addr = ESP_IP4TOADDR(192, 168, 4, 1);
    s_ip_info.gw.addr = ESP_IP4TOADDR(192, 168, 4, 1);
    s_ip_info.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);

    base.ip_info = &s_ip_info;
    base.if_key = "RNDIS_DEF";
    base.if_desc = "rndis";
    base.route_prio = 10;
    memcpy(base.mac, s_rndis.config.mac, 6u);

    memset(&cfg, 0, sizeof(cfg));
    cfg.base = &base;
    /* Ethernet netstack uses the esp_netif driver transmit callback;
     * the Wi-Fi netstack calls wlanif low_level_output directly. */
    cfg.stack = ESP_NETIF_NETSTACK_DEFAULT_ETH;
    s_netif = esp_netif_new(&cfg);
    if (s_netif == NULL) {
        ESP_LOGE(TAG, "esp_netif_new failed");
        return;
    }
    memset(&s_driver, 0, sizeof(s_driver));
    s_driver.base.post_attach = rndis_post_attach;
    err = esp_netif_attach(s_netif, &s_driver);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_netif_attach failed: %d", (int)err);
        return;
    }
    esp_netif_action_start(s_netif, NULL, 0, NULL);
    err = esp_netif_dhcps_start(s_netif);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_netif_dhcps_start: %d", (int)err);
    }
    ESP_LOGI(TAG, "RNDIS netif 192.168.4.1/24 with DHCP server ready");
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
    static const uint8_t mac[6] = { 0x02u, 0x12u, 0x09u,
                                    0x00u, 0x0Bu, 0x01u };
    nyausb_rndis_config_t rc;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    if (esp_netif_init() != ESP_OK) {
        ESP_LOGE(TAG, "esp_netif_init failed");
        return;
    }
    if (esp_event_loop_create_default() != ESP_OK) {
        ESP_LOGE(TAG, "event loop create failed");
        return;
    }

    memset(&rc, 0, sizeof(rc));
    nyausb_rndis_config_defaults(&rc);
    memcpy(rc.mac, mac, 6u);
    rc.interface_string = rom_str("RNDIS");
    nyausb_rndis_init(&s_rndis, NULL, &rc);
    s_rndis.callbacks.frame_rx = cb_frame_rx;

    setup_netif();

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x000Cu;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.device_class = 0xEFu;
    s_cfg.device_subclass = 0x02u;
    s_cfg.device_protocol = 0x01u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb RNDIS");
    s_cfg.serial = rom_str("ESP32S3-RNDIS");

    functions[0] = &s_rndis.function;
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
    ESP_LOGI(TAG, "nyausb RNDIS started (1209:000C)");
    (void)xTaskCreate(usb_task, "nyausb", 4096, NULL, 10, NULL);
}
