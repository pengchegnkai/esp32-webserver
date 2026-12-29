#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <time.h>
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_littlefs.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_chip_info.h"
#include "esp_http_server.h"
#include "esp32_cf.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_strip.h"

/* ---- Configuration ---- */
#define WIFI_RETRIES 100
#define CONFIG_FALLBACK_AFTER_S 600  /* 10 min without IP -> re-enter config mode */
#define WIFI_SSID_MAX 32
#define WIFI_PASS_MAX 64

static const char *TAG = "main";
static int s_retry = 0;
static char s_wifi_ssid[WIFI_SSID_MAX] = "";
static char s_wifi_pass[WIFI_PASS_MAX] = "";
static char s_cf_token[512] = "";
static bool s_sta_mode = false;       /* STA netif exists (AP config mode = false) */
static int  s_dhcp_wait = 0;          /* seconds without a DHCP lease */
static bool s_got_ip = false;         /* first successful DHCP lease */
static int64_t s_sta_started_us = 0;  /* when STA mode started */

/* ---- RGB status LED (WS2812) ----
 * orange blink  - AP config mode (waiting for settings)
 * blue breathe  - connecting to WiFi
 * cyan blink    - WiFi connected, tunnel establishing
 * green solid   - tunnel established
 * red blink     - WiFi lost, reconnecting
 * Change RGB_LED_GPIO if your board wires the LED to another pin.
 */
#define RGB_LED_GPIO 48
#define RGB_LED_NUM  1
#define RGB_LED_BRIGHTNESS 30  /* percent of full scale */

typedef enum {
    LED_MODE_OFF,
    LED_MODE_AP_CONFIG,
    LED_MODE_WIFI_CONNECTING,
    LED_MODE_TUNNEL_CONNECTING,
    LED_MODE_TUNNEL_CONNECTED,
    LED_MODE_WIFI_ERROR,
} led_mode_t;

static led_strip_handle_t s_led;
static volatile led_mode_t s_led_mode = LED_MODE_OFF;

static void led_set_color(uint8_t r, uint8_t g, uint8_t b) {
    /* scale to RGB_LED_BRIGHTNESS percent */
    r = (uint8_t)(r * RGB_LED_BRIGHTNESS / 100);
    g = (uint8_t)(g * RGB_LED_BRIGHTNESS / 100);
    b = (uint8_t)(b * RGB_LED_BRIGHTNESS / 100);
    led_strip_set_pixel(s_led, 0, r, g, b);
    led_strip_refresh(s_led);
}

static void led_task(void *arg) {
    (void)arg;
    uint32_t tick = 0;
    uint32_t phase = 0;
    for (;;) {
        switch (s_led_mode) {
        case LED_MODE_AP_CONFIG: /* orange blink */
            if (tick % 25 < 12) led_set_color(255, 120, 0);
            else                led_set_color(0, 0, 0);
            break;
        case LED_MODE_WIFI_CONNECTING: { /* blue breathe, 1s cycle */
            uint8_t b = (phase < 25) ? (uint8_t)(phase * 255 / 25)
                                     : (uint8_t)((50 - phase) * 255 / 25);
            led_set_color(0, 0, b);
            break;
        }
        case LED_MODE_TUNNEL_CONNECTING: /* cyan blink */
            if (tick % 30 < 15) led_set_color(0, 180, 220);
            else                led_set_color(0, 0, 0);
            /* poll tunnel state ~1x per second */
            if (phase == 0 && tick > 0 && cf_tunnel_is_connected())
                s_led_mode = LED_MODE_TUNNEL_CONNECTED;
            break;
        case LED_MODE_TUNNEL_CONNECTED: /* green solid */
            led_set_color(0, 255, 60);
            /* tunnel may drop while WiFi stays up */
            if (phase == 0 && !cf_tunnel_is_connected())
                s_led_mode = LED_MODE_TUNNEL_CONNECTING;
            break;
        case LED_MODE_WIFI_ERROR: /* red fast blink */
            if (tick % 12 < 6) led_set_color(255, 0, 0);
            else               led_set_color(0, 0, 0);
            break;
        default:
            led_set_color(0, 0, 0);
            break;
        }
        tick++;
        phase = (phase + 1) % 50;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void led_init(void) {
    led_strip_config_t strip_config = {
        .strip_gpio_num = RGB_LED_GPIO,
        .max_leds = RGB_LED_NUM,
        .led_pixel_format = LED_PIXEL_FORMAT_GRB,
        .led_model = LED_MODEL_WS2812,
    };
    led_strip_rmt_config_t rmt_config = {
        .resolution_hz = 10 * 1000 * 1000,
    };
    if (led_strip_new_rmt_device(&strip_config, &rmt_config, &s_led) != ESP_OK) {
        ESP_LOGW(TAG, "RGB LED init failed - status LED disabled");
        return;
    }
    xTaskCreate(led_task, "led_task", 4096, NULL, 4, NULL);
}

/* ---- DHCP watchdog ----
 * Some phone hotspots hand out leases slowly (or drop them). Keep the
 * DHCP client waiting indefinitely: if no lease arrives within
 * DHCP_RESTART_AFTER_S seconds while associated, restart the client so
 * it starts a fresh DISCOVER cycle instead of silently giving up.
 */
#define DHCP_RESTART_AFTER_S 60

static void net_watchdog_task(void *arg) {
    (void)arg;
    esp_netif_t *sta = NULL;
    wifi_ap_record_t ap;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        if (!s_sta_mode) continue;

        /* 10 minutes without an IP -> wipe config and re-enter config mode */
        if (!s_got_ip) {
            int64_t up = (esp_timer_get_time() - s_sta_started_us) / 1000000;
            if (up >= CONFIG_FALLBACK_AFTER_S) {
                ESP_LOGW(TAG, "no IP for %d min - clearing config, entering setup mode", (int)(up / 60));
                nvs_flash_erase();
                esp_restart();
            }
        }

        if (sta == NULL) {
            sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            if (sta == NULL) continue;
        }
        /* only act while associated with an AP */
        if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) continue;

        if (!s_got_ip) {
            /* associated but no lease yet - restart the DHCP client every
               DHCP_RESTART_AFTER_S seconds to start a fresh DISCOVER cycle */
            s_dhcp_wait += 10;
            if (s_dhcp_wait >= DHCP_RESTART_AFTER_S) {
                ESP_LOGW(TAG, "no DHCP lease for %ds, restarting DHCP client", s_dhcp_wait);
                esp_netif_dhcpc_stop(sta);
                vTaskDelay(pdMS_TO_TICKS(500));
                esp_netif_dhcpc_start(sta);
                s_dhcp_wait = 0;
            }
        } else {
            s_dhcp_wait = 0;
        }
    }
}

/* ---- NVS for persistent config ---- */
static esp_err_t save_config(const char *ssid, const char *pass, const char *token) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open("config", NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    
    if (ssid && strlen(ssid) > 0) nvs_set_str(handle, "wifi_ssid", ssid);
    if (pass && strlen(pass) > 0) nvs_set_str(handle, "wifi_pass", pass);
    if (token && strlen(token) > 0) nvs_set_str(handle, "cf_token", token);
    
    err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

static esp_err_t load_config(void) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open("config", NVS_READONLY, &handle);
    if (err != ESP_OK) return err;
    
    size_t size = sizeof(s_wifi_ssid);
    nvs_get_str(handle, "wifi_ssid", s_wifi_ssid, &size);
    
    size = sizeof(s_wifi_pass);
    nvs_get_str(handle, "wifi_pass", s_wifi_pass, &size);
    
    size = sizeof(s_cf_token);
    nvs_get_str(handle, "cf_token", s_cf_token, &size);
    
    nvs_close(handle);
    return ESP_OK;
}

/* ---- Web config server (runs in AP mode) ---- */
static const char* config_html = 
"<!DOCTYPE html><html><head><meta charset='UTF-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>ESP32 配置</title><style>body{font-family:system-ui;max-width:600px;margin:50px auto;padding:20px;background:#f5f5f5}"
"h1{color:#333}form{background:white;padding:30px;border-radius:10px;box-shadow:0 2px 10px rgba(0,0,0,0.1)}"
"label{display:block;margin:15px 0 5px;color:#666;font-weight:500}input{width:100%;padding:10px;border:1px solid #ddd;border-radius:5px;font-size:14px;box-sizing:border-box}"
"button{width:100%;padding:12px;background:#4CAF50;color:white;border:none;border-radius:5px;font-size:16px;cursor:pointer;margin-top:20px}"
"button:hover{background:#45a049}.info{background:#e3f2fd;padding:15px;border-radius:5px;margin-bottom:20px;color:#1976d2}</style></head>"
"<body><h1>🔧 ESP32-S3 网络配置</h1>"
"<div class='info'>配置 WiFi 和 Cloudflare Tunnel 连接信息</div>"
"<form action='/save' method='post'>"
"<label>WiFi 名称 (SSID)</label><input name='ssid' required placeholder='你的WiFi名称'>"
"<label>WiFi 密码</label><input name='pass' type='password' placeholder='WiFi密码'>"
"<label>Cloudflare Tunnel Token</label><input name='token' placeholder='可选，留空使用快速隧道'>"
"<button type='submit'>保存配置</button>"
"</form></body></html>";

static void restart_task(void *arg) {
    vTaskDelay(pdMS_TO_TICKS(3000));
    esp_restart();
}

/* application/x-www-form-urlencoded decode: '+' -> space, %XX -> byte */
static void urldecode_inplace(char *s) {
    char *w = s;
    while (*s) {
        if (*s == '+') { *w++ = ' '; s++; }
        else if (*s == '%' && s[1] && s[2]) {
            char hex[3] = { s[1], s[2], 0 };
            *w++ = (char)strtol(hex, NULL, 16);
            s += 3;
        } else {
            *w++ = *s++;
        }
    }
    *w = '\0';
}

static esp_err_t config_handler(httpd_req_t *req) {
    if (req->method == HTTP_GET) {
        httpd_resp_set_type(req, "text/html");
        httpd_resp_send(req, config_html, strlen(config_html));
        return ESP_OK;
    }
    
    /* Parse POST data */
    char buf[512];
    int ret = httpd_req_recv(req, buf, sizeof(buf)-1);
    if (ret <= 0) return ESP_FAIL;
    buf[ret] = '\0';
    
    /* Simple parsing */
    char *ssid = strstr(buf, "ssid=");
    char *pass = strstr(buf, "pass=");
    char *token = strstr(buf, "token=");
    
    if (ssid) {
        ssid += 5;
        char *end = strchr(ssid, '&');
        if (end) *end = '\0';
        strncpy(s_wifi_ssid, ssid, WIFI_SSID_MAX-1);
        s_wifi_ssid[WIFI_SSID_MAX-1] = '\0';
        urldecode_inplace(s_wifi_ssid);
    }
    if (pass) {
        pass += 5;
        char *end = strchr(pass, '&');
        if (end) *end = '\0';
        strncpy(s_wifi_pass, pass, WIFI_PASS_MAX-1);
        s_wifi_pass[WIFI_PASS_MAX-1] = '\0';
        urldecode_inplace(s_wifi_pass);
    }
    if (token) {
        token += 6;
        char *end = strchr(token, '&');
        if (end) *end = '\0';
        strncpy(s_cf_token, token, sizeof(s_cf_token)-1);
        s_cf_token[sizeof(s_cf_token)-1] = '\0';
        urldecode_inplace(s_cf_token);
    }
    
    /* Save to NVS */
    save_config(s_wifi_ssid, s_wifi_pass, s_cf_token);
    
    httpd_resp_set_type(req, "text/html");
    const char *msg = "<h1>✅ 配置已保存！</h1><p>设备将在3秒后重启并连接WiFi...</p>";
    httpd_resp_send(req, msg, strlen(msg));
    
    /* Restart after 3 seconds */
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
    
    return ESP_OK;
}

static void start_config_ap(void) {
    ESP_LOGI(TAG, "Starting config AP mode...");
    
    /* Start WiFi AP */
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_ap();
    
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&cfg);
    esp_wifi_set_mode(WIFI_MODE_AP);
    
    wifi_config_t ap_config = {
        .ap = {
            .ssid = "ESP32-Setup",
            .ssid_len = strlen("ESP32-Setup"),
            .channel = 1,
            .authmode = WIFI_AUTH_OPEN,
            .password = {0},
            .max_connection = 4,
        },
    };
    esp_wifi_set_config(WIFI_IF_AP, &ap_config);
    esp_wifi_start();
    /* Weak OTG power can brown out the board during WiFi TX bursts
       (association succeeded but DHCP traffic killed the link on this
       setup). Cap TX power to reduce peak current draw. */
    esp_wifi_set_max_tx_power(34);  /* 34 * 0.25 = 8.5 dBm */
    s_led_mode = LED_MODE_AP_CONFIG;
    
    /* Start HTTP server */
    httpd_config_t http_config = HTTPD_DEFAULT_CONFIG();
    http_config.server_port = 80;
    httpd_handle_t server = NULL;
    
    if (httpd_start(&server, &http_config) == ESP_OK) {
        httpd_uri_t config_uri = {
            .uri = "/",
            .method = HTTP_GET,
            .handler = config_handler,
        };
        httpd_register_uri_handler(server, &config_uri);
        
        httpd_uri_t save_uri = {
            .uri = "/save",
            .method = HTTP_POST,
            .handler = config_handler,
        };
        httpd_register_uri_handler(server, &save_uri);
        
        ESP_LOGI(TAG, "Config server started at http://192.168.4.1");
    }
}

/* ---- Normal WiFi STA mode ---- */

/* TLS certificate validation checks the server cert's "not before" date
 * against the system clock. The ESP32 has no battery-backed RTC, so every
 * boot starts near the Unix epoch (1970) until something sets it - without
 * this, every HTTPS handshake (including the Cloudflare quick-tunnel API
 * call) fails cert validation even though WiFi/IP and plain TCP are fine. */
#define SNTP_SYNC_TIMEOUT_MS 10000
#define SNTP_SYNC_RETRIES 3

static void sync_system_time(void) {
    time_t now = time(NULL);
    if (now > 1700000000) {  /* already synced (sometime after Nov 2023) */
        return;
    }

    ESP_LOGI(TAG, "Syncing system time via SNTP...");
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&config);

    for (int i = 0; i < SNTP_SYNC_RETRIES; i++) {
        esp_err_t err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(SNTP_SYNC_TIMEOUT_MS));
        if (err == ESP_OK) {
            now = time(NULL);
            ESP_LOGI(TAG, "Time synced: %s", ctime(&now));
            esp_netif_sntp_deinit();
            return;
        }
        ESP_LOGW(TAG, "SNTP sync attempt %d/%d failed, retrying", i + 1, SNTP_SYNC_RETRIES);
    }
    ESP_LOGW(TAG, "SNTP sync failed after %d attempts - HTTPS requests will likely fail "
                  "cert validation", SNTP_SYNC_RETRIES);
    esp_netif_sntp_deinit();
}

static void start_tunnel(void) {
    /* Mount LittleFS */
    esp_vfs_littlefs_conf_t fs = {
        .base_path = "/www",
        .partition_label = "www",
        .format_if_mount_failed = true,
    };
    if (esp_vfs_littlefs_register(&fs) != ESP_OK) {
        ESP_LOGE(TAG, "LittleFS mount failed");
        return;
    }

    cf_tunnel_config_t cfg = CF_TUNNEL_CONFIG_DEFAULT();
    cfg.tunnel_token = (s_cf_token[0] != '\0') ? s_cf_token : NULL;
    cfg.hostname = NULL;
    cfg.connector_id = NULL;
    cfg.on_request = NULL;

    if (cf_tunnel_init(&cfg) != ESP_OK) return;
    cf_tunnel_start();
}

/* Runs start_tunnel() (LittleFS mount + Cloudflare tunnel init) on its own
 * task with a generous stack, instead of inline in the WiFi/IP event
 * callback. That callback executes on the "sys_evt" task, which has a
 * small default stack; a corrupted LittleFS partition's error-recovery
 * path (or the tunnel library's own init work) can use enough stack to
 * overflow it, crashing and rebooting the whole device right after it
 * gets an IP. Doing the heavy work on a dedicated task isolates any such
 * crash from the system event loop and gives it room to actually run. */
static void tunnel_start_task(void *arg) {
    (void)arg;
    sync_system_time();
    start_tunnel();
    vTaskDelete(NULL);
}

static void wifi_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        int reason = data ? (int)((wifi_event_sta_disconnected_t *)data)->reason : -1;
        ESP_LOGW(TAG, "WiFi disconnected (reason=%d), retry %d/%d", reason, s_retry + 1, WIFI_RETRIES);
        s_led_mode = LED_MODE_WIFI_ERROR;
        if (s_retry < WIFI_RETRIES) { esp_wifi_connect(); s_retry++; }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_retry = 0;
        s_got_ip = true;
        ESP_LOGI(TAG, "IP: " IPSTR, IP2STR(&((ip_event_got_ip_t *)data)->ip_info.ip));
        s_led_mode = LED_MODE_TUNNEL_CONNECTING;
        xTaskCreate(tunnel_start_task, "tunnel_start", 8192, NULL, 5, NULL);
    }
}

static void wifi_init_sta(void) {
    s_sta_mode = true;
    s_got_ip = false;
    s_sta_started_us = esp_timer_get_time();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    
    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wc));
    
    esp_event_handler_instance_t a, b;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_handler, NULL, &a));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_handler, NULL, &b));
    
    wifi_config_t wf = {0};
    strcpy((char*)wf.sta.ssid, s_wifi_ssid);
    strcpy((char*)wf.sta.password, s_wifi_pass);
    
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wf));
    ESP_ERROR_CHECK(esp_wifi_start());
    /* Weak OTG power can brown out the board during WiFi TX bursts
       (association succeeded but DHCP traffic killed the link on this
       setup). Cap TX power to reduce peak current draw. */
    esp_wifi_set_max_tx_power(34);  /* 34 * 0.25 = 8.5 dBm */
    s_led_mode = LED_MODE_WIFI_CONNECTING;
    
    ESP_LOGI(TAG, "Connecting to WiFi: %s", s_wifi_ssid);
    
    xTaskCreate(net_watchdog_task, "net_watchdog", 4096, NULL, 3, NULL);
}

void app_main(void) {
    led_init();
    
    /* Initialize NVS */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    
    /* Load config from NVS */
    load_config();
    
    /* Check if we need config mode */
    if (strlen(s_wifi_ssid) == 0) {
        ESP_LOGW(TAG, "No WiFi config found, starting AP mode for configuration");
        start_config_ap();
        return;
    }
    
    /* Normal STA mode */
    wifi_init_sta();
}
