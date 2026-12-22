/*
 * nyausb ESP32-S3 RNDIS NAT router firmware.
 *
 * USB: 1209:000C "nyausb RNDIS". The RNDIS network interface is exposed to
 * lwIP as a custom esp_netif with a built-in DHCP server (192.168.4.1/24);
 * a host gets an IP over DHCP and its traffic is routed/NATed through the
 * upstream Wi-Fi STA connection.
 */
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_defaults.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "nyausb/nyausb.h"
#include "nyausb_backend_esp32s3.h"

#ifndef CONFIG_NYAUSB_WIFI_SSID
#define CONFIG_NYAUSB_WIFI_SSID ""
#endif
#ifndef CONFIG_NYAUSB_WIFI_PASSWORD
#define CONFIG_NYAUSB_WIFI_PASSWORD ""
#endif

#define RNDIS_TX_QUEUE_LEN 32u

static const char *TAG = "nyausb_rndis";

static nyausb_rndis_t s_rndis;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

typedef struct rndis_netif_driver {
    esp_netif_driver_base_t base;
} rndis_netif_driver_t;

typedef struct rndis_tx_frame {
    uint16_t len;
    uint8_t data[];
} rndis_tx_frame_t;

static rndis_netif_driver_t s_driver;
static esp_netif_t *s_netif;
static esp_netif_t *s_sta_netif;
static esp_netif_ip_info_t s_ip_info;
static QueueHandle_t s_tx_queue;
static uint32_t s_tx_frames;
static uint32_t s_tx_dropped;
static uint32_t s_rx_frames;
static uint32_t s_rx_dropped;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

/* lwIP -> USB. The frame is queued and drained from usb_task because
 * nyausb_rndis_send() only has a single in-flight TX buffer. */
static esp_err_t rndis_transmit(void *h, void *buffer, size_t len)
{
    rndis_tx_frame_t *f;
    (void)h;
    if (buffer == NULL || len < 14u || len > (size_t)NYAUSB_RNDIS_FRAME_MAX) {
        return ESP_FAIL;
    }
    f = (rndis_tx_frame_t *)malloc(sizeof(*f) + len);
    if (f == NULL) {
        s_tx_dropped++;
        return ESP_FAIL;
    }
    f->len = (uint16_t)len;
    memcpy(f->data, buffer, len);
    if (s_tx_queue == NULL || xQueueSend(s_tx_queue, &f, 0) != pdTRUE) {
        free(f);
        s_tx_dropped++;
        return ESP_FAIL;
    }
    return ESP_OK;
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
        s_rx_dropped++;
        return;
    }
    memcpy(buf, frame, len);
    if (esp_netif_receive(s_netif, buf, len, NULL) != ESP_OK) {
        s_rx_dropped++;
        free(buf);
    } else {
        s_rx_frames++;
    }
}

/* Configure the DNS server sent to RNDIS DHCP clients. lwIP has no DNS proxy,
 * so clients must get a real upstream resolver reachable through NAPT.
 * The DNS offer flag can only be changed while the DHCP server is stopped
 * (ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED otherwise), and the DNS address
 * itself can be updated at any time. */
static esp_err_t enable_dhcp_dns_option(void)
{
    uint8_t offer_dns = 1u;
    esp_err_t err;

    err = esp_netif_dhcps_option(s_netif, ESP_NETIF_OP_SET,
                                 ESP_NETIF_DOMAIN_NAME_SERVER,
                                 &offer_dns, sizeof(offer_dns));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "dhcps DNS option failed: %d", (int)err);
    }
    return err;
}

static esp_err_t set_dhcp_dns(const esp_ip4_addr_t *ip)
{
    esp_netif_dns_info_t dns;
    esp_err_t err;

    memset(&dns, 0, sizeof(dns));
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = ip->addr;
    err = esp_netif_set_dns_info(s_netif, ESP_NETIF_DNS_MAIN, &dns);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "dhcps set DNS failed: %d", (int)err);
    }
    return err;
}

static void update_dhcp_dns_from_sta(void)
{
    esp_netif_dns_info_t dns;

    if (s_sta_netif == NULL) {
        return;
    }
    memset(&dns, 0, sizeof(dns));
    if (esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns) != ESP_OK ||
        dns.ip.type != ESP_IPADDR_TYPE_V4 ||
        dns.ip.u_addr.ip4.addr == 0u) {
        ESP_LOGW(TAG, "no upstream DNS from Wi-Fi, keeping 8.8.8.8");
        return;
    }
    if (set_dhcp_dns(&dns.ip.u_addr.ip4) == ESP_OK) {
        ESP_LOGI(TAG, "RNDIS DHCP DNS -> " IPSTR,
                 IP2STR(&dns.ip.u_addr.ip4));
    }
}

static void setup_netif(void)
{
    esp_netif_config_t cfg;
    esp_netif_inherent_config_t base = ESP_NETIF_INHERENT_DEFAULT_WIFI_AP();
    esp_ip4_addr_t fallback_dns;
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
    /* DHCP server options must be configured before the netif is started:
     * esp_netif_action_start() brings lwIP up and starts DHCPS automatically.
     * Fallback DNS works through NAPT even before Wi-Fi has an IP. */
    (void)enable_dhcp_dns_option();
    fallback_dns.addr = ESP_IP4TOADDR(8, 8, 8, 8);
    (void)set_dhcp_dns(&fallback_dns);
    esp_netif_action_start(s_netif, NULL, 0, NULL);
    ESP_LOGI(TAG, "RNDIS netif 192.168.4.1/24 with DHCP server ready");
}

static void wifi_event_handler(void *arg, esp_event_base_t base,
                               int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        ESP_LOGI(TAG, "Wi-Fi STA start, connecting to \"%s\"",
                 CONFIG_NYAUSB_WIFI_SSID);
        (void)esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = (wifi_event_sta_disconnected_t *)data;
        ESP_LOGW(TAG, "Wi-Fi disconnected (reason=%d), reconnecting",
                 (d != NULL) ? (int)d->reason : -1);
        (void)esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        esp_err_t err;
        ESP_LOGI(TAG, "Wi-Fi got IP " IPSTR ", gw " IPSTR,
                 IP2STR(&e->ip_info.ip), IP2STR(&e->ip_info.gw));
        err = esp_netif_napt_enable(s_netif);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "esp_netif_napt_enable failed: %d", (int)err);
        } else {
            ESP_LOGI(TAG, "NAPT enabled on RNDIS netif");
        }
        update_dhcp_dns_from_sta();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        ESP_LOGW(TAG, "Wi-Fi lost IP, disabling NAPT");
        (void)esp_netif_napt_disable(s_netif);
    }
}

static void wifi_init_sta(void)
{
    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    wifi_config_t wc;
    esp_err_t err;

    s_sta_netif = esp_netif_create_default_wifi_sta();
    if (s_sta_netif == NULL) {
        ESP_LOGE(TAG, "esp_netif_create_default_wifi_sta failed");
        return;
    }
    err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init failed: %d", (int)err);
        return;
    }
    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                              wifi_event_handler, NULL, NULL);
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(IP_EVENT,
                                                  IP_EVENT_STA_GOT_IP,
                                                  wifi_event_handler, NULL, NULL);
    }
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(IP_EVENT,
                                                  IP_EVENT_STA_LOST_IP,
                                                  wifi_event_handler, NULL, NULL);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "event handler register failed: %d", (int)err);
        return;
    }
    memset(&wc, 0, sizeof(wc));
    strncpy((char *)wc.sta.ssid, CONFIG_NYAUSB_WIFI_SSID,
            sizeof(wc.sta.ssid) - 1u);
    strncpy((char *)wc.sta.password, CONFIG_NYAUSB_WIFI_PASSWORD,
            sizeof(wc.sta.password) - 1u);
    wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    wc.sta.pmf_cfg.capable = true;
    wc.sta.pmf_cfg.required = false;
    wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_ps(WIFI_PS_NONE);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi STA setup failed: %d", (int)err);
    }
}

/* Drain frames queued by lwIP into the single RNDIS bulk IN buffer. */
static void rndis_tx_drain(void)
{
    rndis_tx_frame_t *f = NULL;

    if (s_tx_queue == NULL) {
        return;
    }
    while (xQueuePeek(s_tx_queue, &f, 0) == pdTRUE) {
        nyausb_status_t st = nyausb_rndis_send(&s_rndis, f->data, f->len);
        if (st == NYAUSB_ERR_BUSY) {
            break;
        }
        xQueueReceive(s_tx_queue, &f, 0);
        free(f);
        if (st == NYAUSB_OK) {
            s_tx_frames++;
        } else {
            s_tx_dropped++;
        }
    }
}

static void usb_task(void *arg)
{
    uint32_t tick = 0u;
    (void)arg;
    for (;;) {
        nyausb_task(&s_dev);
        rndis_tx_drain();
        if ((++tick % 5000u) == 0u) {
            ESP_LOGI(TAG, "stats: tx=%lu tx_drop=%lu rx=%lu rx_drop=%lu",
                     (unsigned long)s_tx_frames,
                     (unsigned long)s_tx_dropped,
                     (unsigned long)s_rx_frames,
                     (unsigned long)s_rx_dropped);
        }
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
    esp_err_t err;

    err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        (void)nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init failed: %d", (int)err);
        return;
    }
    if (esp_netif_init() != ESP_OK) {
        ESP_LOGE(TAG, "esp_netif_init failed");
        return;
    }
    if (esp_event_loop_create_default() != ESP_OK) {
        ESP_LOGE(TAG, "event loop create failed");
        return;
    }

    s_tx_queue = xQueueCreate(RNDIS_TX_QUEUE_LEN, sizeof(rndis_tx_frame_t *));
    if (s_tx_queue == NULL) {
        ESP_LOGE(TAG, "tx queue create failed");
        return;
    }

    memset(&rc, 0, sizeof(rc));
    nyausb_rndis_config_defaults(&rc);
    memcpy(rc.mac, mac, 6u);
    rc.interface_string = rom_str("RNDIS");
    nyausb_rndis_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.frame_rx = cb_frame_rx;
    nyausb_rndis_init(&s_rndis, NULL, &rc, &cb);
    /* Keep link_up = 1 (OID_GEN_MEDIA_CONNECT_STATUS = connected): the RNDIS
     * virtual Ethernet link is always up while USB is configured. Reporting
     * it down before Wi-Fi connects makes Windows mark the adapter as
     * media-disconnected and it does not recover on a later Wi-Fi connect. */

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
    wifi_init_sta();
    ESP_LOGI(TAG, "nyausb RNDIS NAT router started (1209:000C)");
    (void)xTaskCreate(usb_task, "nyausb", 4096, NULL, 10, NULL);
}
