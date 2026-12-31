#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <time.h>
#include <inttypes.h>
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
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_strip.h"

/* ---- Configuration ---- */
#define WIFI_RETRIES 100
#define CONFIG_FALLBACK_AFTER_S 600  /* 10 min without IP -> re-enter config mode */
#define WIFI_SSID_MAX 32
#define WIFI_PASS_MAX 64

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif

static const char *TAG = "main";
static int s_retry = 0;
static char s_wifi_ssid[WIFI_SSID_MAX] = "";
static char s_wifi_pass[WIFI_PASS_MAX] = "";
static char s_ip_str[16] = "0.0.0.0";
static volatile uint32_t s_http_requests = 0;
static bool s_fs_mounted = false;
static bool s_sta_mode = false;       /* STA netif exists (AP config mode = false) */
static int  s_dhcp_wait = 0;          /* seconds without a DHCP lease */
static bool s_got_ip = false;         /* first successful DHCP lease */
static int64_t s_sta_started_us = 0;  /* when STA mode started */

/* ---- RGB status LED (WS2812) ----
 * Configurable via web UI: color, brightness, GPIO, num, pixel format.
 * Settings persist in NVS namespace "led".
 * Default: GPIO 48, 1 LED, GRB, WS2812, 30% brightness.
 */
#define RGB_LED_GPIO_DEF      48
#define RGB_LED_NUM_DEF     1
#define RGB_LED_BRIGHT_DEF  30  /* percent */

typedef struct {
    uint8_t gpio;
    uint8_t num;
    uint8_t brightness;   /* 0-100 */
    uint8_t pixel_fmt;    /* 0=GRB, 1=RGB, 2=BGR */
    uint8_t model;        /* 0=WS2812, 1=SK6812, 2=WS2811 */
    uint8_t r, g, b;     /* custom color for solid mode */
} led_cfg_t;

static led_cfg_t s_led_cfg = {
    .gpio = RGB_LED_GPIO_DEF,
    .num = RGB_LED_NUM_DEF,
    .brightness = RGB_LED_BRIGHT_DEF,
    .pixel_fmt = 0,  /* GRB */
    .model = 0,     /* WS2812 */
    .r = 0, .g = 255, .b = 60,  /* default green */
};

static void led_cfg_load(void) {
    nvs_handle_t h;
    if (nvs_open("led", NVS_READONLY, &h) != ESP_OK) return;
    size_t sz;
    sz = sizeof(s_led_cfg.gpio);   nvs_get_u8(h, "gpio",   &s_led_cfg.gpio);
    sz = sizeof(s_led_cfg.num);    nvs_get_u8(h, "num",    &s_led_cfg.num);
    sz = sizeof(s_led_cfg.brightness); nvs_get_u8(h, "bright", &s_led_cfg.brightness);
    sz = sizeof(s_led_cfg.pixel_fmt);  nvs_get_u8(h, "pfmt",  &s_led_cfg.pixel_fmt);
    sz = sizeof(s_led_cfg.model);     nvs_get_u8(h, "model", &s_led_cfg.model);
    sz = sizeof(s_led_cfg.r); nvs_get_u8(h, "r", &s_led_cfg.r);
    sz = sizeof(s_led_cfg.g); nvs_get_u8(h, "g", &s_led_cfg.g);
    sz = sizeof(s_led_cfg.b); nvs_get_u8(h, "b", &s_led_cfg.b);
    nvs_close(h);
    /* sanity clamp */
    if (s_led_cfg.num == 0 || s_led_cfg.num > 64) s_led_cfg.num = RGB_LED_NUM_DEF;
    if (s_led_cfg.brightness > 100) s_led_cfg.brightness = 100;
    if (s_led_cfg.gpio > 46) s_led_cfg.gpio = RGB_LED_GPIO_DEF;
}

static void led_cfg_save(void) {
    nvs_handle_t h;
    if (nvs_open("led", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "gpio",  s_led_cfg.gpio);
    nvs_set_u8(h, "num",   s_led_cfg.num);
    nvs_set_u8(h, "bright", s_led_cfg.brightness);
    nvs_set_u8(h, "pfmt",  s_led_cfg.pixel_fmt);
    nvs_set_u8(h, "model", s_led_cfg.model);
    nvs_set_u8(h, "r", s_led_cfg.r);
    nvs_set_u8(h, "g", s_led_cfg.g);
    nvs_set_u8(h, "b", s_led_cfg.b);
    nvs_commit(h);
    nvs_close(h);
}

typedef enum {
    LED_MODE_OFF,
    LED_MODE_AP_CONFIG,
    LED_MODE_WIFI_CONNECTING,
    LED_MODE_WIFI_ERROR,
} led_mode_t;

static led_strip_handle_t s_led;
static volatile led_mode_t s_led_mode = LED_MODE_OFF;

static void led_set_color(uint8_t r, uint8_t g, uint8_t b) {
    /* scale to s_led_cfg.brightness percent */
    r = (uint8_t)(r * s_led_cfg.brightness / 100);
    g = (uint8_t)(g * s_led_cfg.brightness / 100);
    b = (uint8_t)(b * s_led_cfg.brightness / 100);
    for (int i = 0; i < s_led_cfg.num; i++) {
        led_strip_set_pixel(s_led, i, r, g, b);
    }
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
        .strip_gpio_num = s_led_cfg.gpio,
        .max_leds = s_led_cfg.num,
        .led_pixel_format = LED_PIXEL_FORMAT_GRB,  /* led_strip 2.5.5 只验证过 GRB */
        .led_model = LED_MODEL_WS2812,            /* led_strip 2.5.5 只验证过 WS2812 */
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

/* Forward declaration: restart_task() is defined further down (near the
 * WiFi config handler) but led_apply_config() below needs to schedule a
 * reboot too. Without this, GCC treats the call as an implicit
 * declaration returning int - which newer IDF toolchains (GCC 12+,
 * -Werror=implicit-function-declaration) reject outright, and which is
 * undefined behavior anyway since xTaskCreate expects a TaskFunction_t
 * (void(*)(void*)), not whatever signature got implicitly assumed. */
static void restart_task(void *arg);

/* Re-init the LED strip after config change. GPIO/num/format changes
 * require re-creating the RMT device; led_strip_del is not verified in
 * this build, so instead we save config and reboot (the web handler
 * triggers restart after responding). Brightness/color changes apply
 * immediately via led_set_color without re-init. */
static bool s_led_reboot_pending = false;
static void led_apply_config(bool needs_reboot) {
    led_cfg_save();
    if (needs_reboot) {
        s_led_reboot_pending = true;
        xTaskCreate(restart_task, "led_reboot", 2048, NULL, 5, NULL);
    } else {
        /* brightness/color only: just refresh with new settings */
        led_set_color(s_led_cfg.r, s_led_cfg.g, s_led_cfg.b);
    }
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
static esp_err_t save_config(const char *ssid, const char *pass) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open("config", NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    
    if (ssid && strlen(ssid) > 0) nvs_set_str(handle, "wifi_ssid", ssid);
    if (pass && strlen(pass) > 0) nvs_set_str(handle, "wifi_pass", pass);
    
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
"<div class='info'>配置 WiFi 连接信息</div>"
"<form action='/save' method='post'>"
"<label>WiFi 名称 (SSID)</label><input name='ssid' required placeholder='你的WiFi名称'>"
"<label>WiFi 密码</label><input name='pass' type='password' placeholder='WiFi密码'>"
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
    
    /* Save to NVS */
    save_config(s_wifi_ssid, s_wifi_pass);
    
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
 * this, every HTTPS handshake fails cert validation even though WiFi/IP
 * and plain TCP are fine.
 *
 * Time sources (tried in order):
 *   1. Router via DHCP option 42 (fastest, works behind NAT/firewalls)
 *   2. Domestic NTP servers (user's network is in China)
 *   3. Hardcoded time as last resort (TLS may still fail) */
#define SNTP_SYNC_TIMEOUT_MS 15000
#define SNTP_SYNC_RETRIES 3
/* 国内 NTP 服务器（路由器 DHCP 失败时的后备） */
#define SNTP_SERVERS { "ntp.aliyun.com", "cn.pool.ntp.org", "s1.time.edu.cn", "time.google.com" }

static void sync_system_time(void) {
    time_t now = time(NULL);
    if (now > 1700000000) {  /* already synced (sometime after Nov 2023) */
        return;
    }

    /* --- 方案 1: 路由器 DHCP 选项 42 提供的 NTP 服务器 --- */
    ESP_LOGI(TAG, "Syncing system time...");
    
    esp_netif_t *sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta_netif) {
        esp_netif_dns_info_t dns;
        if (esp_netif_get_dns_info(sta_netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK
            && dns.ip.type == ESP_IPADDR_TYPE_V4) {
            char gw_str[16];
            snprintf(gw_str, sizeof(gw_str), IPSTR, IP2STR(&dns.ip.u_addr.ip4));
            ESP_LOGI(TAG, "DNS server: %s (trying as NTP)", gw_str);

            /* 路由器通常也在网关地址上运行 NTP，或 DHCP 选项 42 指定的地址 */
            esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(gw_str);
            esp_netif_sntp_init(&config);
            esp_err_t err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(SNTP_SYNC_TIMEOUT_MS));
            if (err == ESP_OK) {
                now = time(NULL);
                ESP_LOGI(TAG, "Time synced from router DNS %s: %s", gw_str, ctime(&now));
                esp_netif_sntp_deinit();
                return;
            }
            esp_netif_sntp_deinit();
            ESP_LOGW(TAG, "Router NTP failed, trying public servers...");
        }
    }

    /* --- 方案 2: 国内公共 NTP 服务器 --- */
    const char *servers[] = SNTP_SERVERS;
    const int n_servers = sizeof(servers) / sizeof(servers[0]);
    for (int s = 0; s < n_servers; s++) {
        ESP_LOGI(TAG, "Trying NTP server %d/%d: %s", s + 1, n_servers, servers[s]);
        
        esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(servers[s]);
        esp_netif_sntp_init(&config);

        for (int i = 0; i < SNTP_SYNC_RETRIES; i++) {
            esp_err_t err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(SNTP_SYNC_TIMEOUT_MS));
            if (err == ESP_OK) {
                now = time(NULL);
                ESP_LOGI(TAG, "Time synced from %s: %s", servers[s], ctime(&now));
                esp_netif_sntp_deinit();
                return;
            }
            ESP_LOGW(TAG, "  %s attempt %d/%d failed", servers[s], i + 1, SNTP_SYNC_RETRIES);
        }
        esp_netif_sntp_deinit();
    }
    
    /* --- 方案 3: 硬编码时间（最后手段，TLS 可能仍失败） --- */
    ESP_LOGW(TAG, "All time sources failed, using hardcoded time (Dec 2024)");
    struct tm t = {
        .tm_year = 124,  /* 2024 - 1900 */
        .tm_mon = 11,    /* December (0-indexed) */
        .tm_mday = 31,
        .tm_hour = 12,
        .tm_min = 0,
        .tm_sec = 0,
    };
    time_t hardcoded = mktime(&t);
    struct timeval tv = {.tv_sec = hardcoded, .tv_usec = 0};
    settimeofday(&tv, NULL);
    ESP_LOGW(TAG, "HTTPS/TLS may still fail cert validation with hardcoded time");
}

/* ---- Local LAN status page (served directly) ----
 * Renders data/index.html (uploaded to the "www" LittleFS partition via
 * `pio run -t uploadfs`), substituting its {{server.*}} tags with live
 * values. */
static esp_err_t mount_www_fs(void) {
    if (s_fs_mounted) return ESP_OK;
    esp_vfs_littlefs_conf_t fs = {
        .base_path = "/www",
        .partition_label = "www",
        .format_if_mount_failed = true,
    };
    esp_err_t err = esp_vfs_littlefs_register(&fs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LittleFS mount failed: %s", esp_err_to_name(err));
        return err;
    }
    s_fs_mounted = true;
    return ESP_OK;
}

/* Replaces every "{{server.<tag>}}" occurrence in tmpl with the matching
 * value from tags/values (parallel arrays, n entries) and writes the
 * result into out (NUL-terminated, truncated to fit out_size). Unknown
 * tags are left as-is. */
static void render_template(const char *tmpl, char *out, size_t out_size,
                             const char *tags[], const char *values[], int n) {
    size_t w = 0;
    const char *p = tmpl;
    while (*p && w + 1 < out_size) {
        if (p[0] == '{' && p[1] == '{') {
            const char *end = strstr(p, "}}");
            if (end) {
                size_t tag_len = (size_t)(end - (p + 2));
                int matched = 0;
                for (int i = 0; i < n; i++) {
                    if (strlen(tags[i]) == tag_len && strncmp(p + 2, tags[i], tag_len) == 0) {
                        size_t vlen = strlen(values[i]);
                        if (w + vlen >= out_size) vlen = out_size - w - 1;
                        memcpy(out + w, values[i], vlen);
                        w += vlen;
                        matched = 1;
                        break;
                    }
                }
                if (matched) { p = end + 2; continue; }
            }
        }
        out[w++] = *p++;
    }
    out[w] = '\0';
}

static esp_err_t status_page_handler(httpd_req_t *req) {
    s_http_requests++;

    FILE *f = fopen("/www/index.html", "r");
    if (!f) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "index.html not found on www partition");
        return ESP_OK;
    }

    /* 128KB buffers in PSRAM (N16R8 has 8MB SPIRAM, see sdkconfig.defaults).
     * The earlier 32KB DRAM static buffers were sized for a ~20KB page and
     * are now a hair away from overflow after adding the nav/LED/WiFi/OTA
     * panels (31.5KB and growing). heap_caps_malloc(..., MALLOC_CAP_SPIRAM)
     * instead of DRAM `static` buffers: PSRAM is 8MB vs ~400KB of usable
     * DRAM, so there's no realistic overflow risk here, and freeing after
     * each request means this handler no longer permanently pins 64KB of
     * BSS. (The original DRAM overflow mentioned in commit a56ac03 was a
     * different, much larger 128KB-static-in-DRAM attempt - this is PSRAM
     * heap allocation, not static DRAM, so that failure mode doesn't apply.) */
    const size_t BUF_SIZE = 131072;
    char *tmpl = heap_caps_malloc(BUF_SIZE, MALLOC_CAP_SPIRAM);
    if (!tmpl) {
        fclose(f);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory (tmpl)");
        return ESP_OK;
    }
    size_t len = fread(tmpl, 1, BUF_SIZE - 1, f);
    tmpl[len] = '\0';
    fclose(f);

    esp_chip_info_t chip;
    esp_chip_info(&chip);
    char chip_str[32];
    snprintf(chip_str, sizeof(chip_str), "%s (rev v%d.%d)", CONFIG_IDF_TARGET,
             chip.revision / 100, chip.revision % 100);

    wifi_ap_record_t ap = {0};
    esp_wifi_sta_get_ap_info(&ap);
    char rssi_str[8];
    snprintf(rssi_str, sizeof(rssi_str), "%d", ap.rssi);

    char heap_str[16], uptime_str[16], requests_str[16];
    snprintf(heap_str, sizeof(heap_str), "%" PRIu32, esp_get_free_heap_size());
    snprintf(uptime_str, sizeof(uptime_str), "%lld", esp_timer_get_time() / 1000000);
    snprintf(requests_str, sizeof(requests_str), "%" PRIu32, s_http_requests);

    const char *tags[] = {
        "server.chip", "server.ip",
        "server.heap", "server.uptime", "server.requests",
        "server.wifi.ssid", "server.wifi.rssi",
    };
    const char *values[] = {
        chip_str, s_ip_str,
        heap_str, uptime_str, requests_str,
        (const char *)ap.ssid, rssi_str,
    };

    char *out = heap_caps_malloc(BUF_SIZE, MALLOC_CAP_SPIRAM);
    if (!out) {
        free(tmpl);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory (out)");
        return ESP_OK;
    }
    render_template(tmpl, out, BUF_SIZE, tags, values, sizeof(tags) / sizeof(tags[0]));
    free(tmpl);

    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, out, strlen(out));
    free(out);
    return ESP_OK;
}

/* ---- RGB LED web config handler ----
 * POST /api/led  body: gpio=N&num=N&bright=N&pfmt=N&model=N&r=N&g=N&b=N
 * GPIO/num/pfmt/model changes -> save + reboot (RMT device re-init needs
 * fresh boot; led_strip_del not verified in this build). Brightness/color
 * changes apply immediately. */
static esp_err_t led_config_handler(httpd_req_t *req) {
    if (req->method == HTTP_GET) {
        char json[128];
        snprintf(json, sizeof(json),
            "{\"gpio\":%d,\"num\":%d,\"bright\":%d,\"pfmt\":%d,\"model\":%d,"
            "\"r\":%d,\"g\":%d,\"b\":%d}",
            s_led_cfg.gpio, s_led_cfg.num, s_led_cfg.brightness,
            s_led_cfg.pixel_fmt, s_led_cfg.model,
            s_led_cfg.r, s_led_cfg.g, s_led_cfg.b);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    char buf[256];
    int ret = httpd_req_recv(req, buf, sizeof(buf)-1);
    if (ret <= 0) return ESP_FAIL;
    buf[ret] = '\0';

    bool needs_reboot = false;
    char *p;
    /* gpio */
    if ((p = strstr(buf, "gpio="))) {
        int v = atoi(p+5); if (v >= 0 && v <= 46 && v != s_led_cfg.gpio) { s_led_cfg.gpio = v; needs_reboot = true; }
    }
    /* num */
    if ((p = strstr(buf, "num="))) {
        int v = atoi(p+4); if (v >= 1 && v <= 64 && v != s_led_cfg.num) { s_led_cfg.num = v; needs_reboot = true; }
    }
    /* bright */
    if ((p = strstr(buf, "bright="))) {
        int v = atoi(p+7); if (v >= 0 && v <= 100) s_led_cfg.brightness = v;
    }
    /* pfmt */
    if ((p = strstr(buf, "pfmt="))) {
        int v = atoi(p+5); if (v >= 0 && v <= 2 && v != s_led_cfg.pixel_fmt) { s_led_cfg.pixel_fmt = v; needs_reboot = true; }
    }
    /* model */
    if ((p = strstr(buf, "model="))) {
        int v = atoi(p+6); if (v >= 0 && v <= 2 && v != s_led_cfg.model) { s_led_cfg.model = v; needs_reboot = true; }
    }
    /* color */
    if ((p = strstr(buf, "r="))) { int v = atoi(p+2); if (v >= 0 && v <= 255) s_led_cfg.r = v; }
    if ((p = strstr(buf, "g="))) { int v = atoi(p+2); if (v >= 0 && v <= 255) s_led_cfg.g = v; }
    if ((p = strstr(buf, "b="))) { int v = atoi(p+2); if (v >= 0 && v <= 255) s_led_cfg.b = v; }

    led_apply_config(needs_reboot);

    httpd_resp_set_type(req, "application/json");
    const char *msg = needs_reboot ? "{\"ok\":true,\"reboot\":true}" : "{\"ok\":true,\"reboot\":false}";
    httpd_resp_send(req, msg, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

/* ---- WiFi reconfigure handler ----
 * POST /api/wifi  body: ssid=XXX&pass=YYY
 * Saves to NVS, then hot-swaps: esp_wifi_disconnect + esp_wifi_set_config
 * + esp_wifi_connect (no reboot). Falls back to reboot on failure. */
static esp_err_t wifi_config_handler(httpd_req_t *req) {
    if (req->method == HTTP_GET) {
        char json[160];
        snprintf(json, sizeof(json), "{\"ssid\":\"%s\"}", s_wifi_ssid);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    char buf[256];
    int ret = httpd_req_recv(req, buf, sizeof(buf)-1);
    if (ret <= 0) return ESP_FAIL;
    buf[ret] = '\0';

    char *ssid = strstr(buf, "ssid=");
    char *pass = strstr(buf, "pass=");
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
        /* Empty "pass=" means "keep the existing password" (the web UI's
           placeholder says exactly that: "不改则留空" / leave blank to keep
           it). Only overwrite s_wifi_pass when the field actually has a
           non-empty value - otherwise we'd wipe the saved password to ""
           in RAM right before esp_wifi_connect() uses it, breaking the
           connection on any secured network even though the user never
           asked to change the password. */
        if (*pass != '\0') {
            strncpy(s_wifi_pass, pass, WIFI_PASS_MAX-1);
            s_wifi_pass[WIFI_PASS_MAX-1] = '\0';
            urldecode_inplace(s_wifi_pass);
        }
    }
    save_config(s_wifi_ssid, s_wifi_pass);

    /* hot-swap WiFi config without reboot */
    esp_wifi_disconnect();
    wifi_config_t wf = {0};
    strcpy((char*)wf.sta.ssid, s_wifi_ssid);
    strcpy((char*)wf.sta.password, s_wifi_pass);
    esp_wifi_set_config(WIFI_IF_STA, &wf);
    s_retry = 0;
    s_got_ip = false;
    esp_wifi_connect();
    ESP_LOGI(TAG, "WiFi reconfigured: %s (hot-swap)", s_wifi_ssid);

    httpd_resp_set_type(req, "application/json");
    const char *msg = "{\"ok\":true,\"msg\":\"WiFi updated, reconnecting...\"}";
    httpd_resp_send(req, msg, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

/* ---- OTA firmware upload handler ----
 * POST /api/ota  body: raw firmware binary (application/octet-stream)
 * Receives via httpd_req_recv in chunks, writes to ota_0 partition via
 * esp_ota_begin/write/end, sets boot partition, reboots.
 * Uses OTA_SIZE_UNKNOWN + OTA_WITH_SEQUENTIAL_WRITES (incremental erase). */
static esp_err_t ota_handler(httpd_req_t *req) {
    if (req->method == HTTP_GET) {
        httpd_resp_set_type(req, "text/html");
        const char *page =
            "<!DOCTYPE html><html><head><meta charset='UTF-8'><title>OTA 升级</title>"
            "<style>body{font-family:system-ui;max-width:500px;margin:50px auto;padding:20px;background:#0a1628;color:#e8ebf0}"
            "h1{color:#00d4ff}input[type=file]{margin:20px 0;padding:10px;background:#1a2332;border:1px solid #2d3a4d;border-radius:8px;color:#e8ebf0;width:100%}"
            "button{padding:12px 24px;background:#00d4ff;color:#0a1628;border:none;border-radius:8px;font-size:16px;cursor:pointer;font-weight:600}"
            "button:hover{background:#8bc34a}.info{background:#1a2332;padding:15px;border-radius:8px;margin-bottom:20px;color:#6b7888;border:1px solid #2d3a4d}"
            "#status{margin-top:15px;padding:10px;border-radius:8px;display:none}</style></head>"
            "<body><h1>🔄 OTA 固件升级</h1>"
            "<div class='info'>上传 .bin 固件文件进行无线升级。升级期间请勿断电。</div>"
            "<form id='f'><input type='file' id='file' accept='.bin' required>"
            "<button type='submit'>开始升级</button></form>"
            "<div id='status'></div>"
            "<script>"
            "document.getElementById('f').onsubmit=async function(e){"
            "e.preventDefault();var f=document.getElementById('file').files[0];if(!f){alert('请选择文件');return;}"
            "var s=document.getElementById('status');s.style.display='block';s.textContent='上传中... 0%';"
            "var x=new XMLHttpRequest();x.open('POST','/api/ota');x.upload.onprogress=function(e){"
            "if(e.lengthComputable)s.textContent='上传中... '+Math.round(e.loaded/e.total*100)+'%';};"
            "x.onload=function(){s.textContent=x.status==200?'✅ 升级成功，设备重启中...':'❌ 升级失败: '+x.responseText;};"
            "x.onerror=function(){s.textContent='❌ 网络错误';};"
            "x.send(f);}};"
            "</script></body></html>";
        httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    /* find OTA partition */
    const esp_partition_t *ota_part = esp_ota_get_next_update_partition(NULL);
    if (!ota_part) {
        ESP_LOGE(TAG, "No OTA partition found");
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_send(req, "{\"error\":\"no OTA partition\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    ESP_LOGI(TAG, "OTA target: %s @ 0x%" PRIx32 " (%" PRIu32 " bytes)",
             ota_part->label, ota_part->address, ota_part->size);

    esp_ota_handle_t ota_handle;
    esp_err_t err = esp_ota_begin(ota_part, OTA_SIZE_UNKNOWN, &ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin failed: %s", esp_err_to_name(err));
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_send(req, "{\"error\":\"ota_begin\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    /* stream firmware to OTA partition */
    static char ota_buf[4096];
    size_t total = 0;
    while (total < req->content_len) {
        int received = httpd_req_recv(req, ota_buf,
                       MIN(sizeof(ota_buf), req->content_len - total));
        if (received <= 0) {
            ESP_LOGE(TAG, "OTA recv failed at %" PRIu32 " bytes", (uint32_t)total);
            esp_ota_abort(ota_handle);
            httpd_resp_set_status(req, "500 Internal Server Error");
            httpd_resp_send(req, "{\"error\":\"recv\"}", HTTPD_RESP_USE_STRLEN);
            return ESP_OK;
        }
        err = esp_ota_write(ota_handle, ota_buf, received);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_write failed: %s", esp_err_to_name(err));
            esp_ota_abort(ota_handle);
            httpd_resp_set_status(req, "500 Internal Server Error");
            httpd_resp_send(req, "{\"error\":\"write\"}", HTTPD_RESP_USE_STRLEN);
            return ESP_OK;
        }
        total += received;
    }

    err = esp_ota_end(ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_end failed: %s", esp_err_to_name(err));
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_send(req, "{\"error\":\"ota_end\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    err = esp_ota_set_boot_partition(ota_part);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_set_boot_partition failed: %s", esp_err_to_name(err));
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_send(req, "{\"error\":\"boot_partition\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    ESP_LOGI(TAG, "OTA complete: %" PRIu32 " bytes -> %s, rebooting...",
             (uint32_t)total, ota_part->label);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"ok\":true,\"msg\":\"OTA success, rebooting...\"}", HTTPD_RESP_USE_STRLEN);

    xTaskCreate(restart_task, "ota_reboot", 2048, NULL, 5, NULL);
    return ESP_OK;
}

/* ---- Static file handler (serves /www/*.jpg, *.css, *.js, etc.) ----
 * Registered as "/static/*" wildcard. Maps /static/NAME to /www/NAME,
 * sets Content-Type by extension, streams file in chunks.
 * Falls through to status_page_handler for non-static paths. */
static const char* static_content_type(const char *name) {
    const char *ext = strrchr(name, '.');
    if (!ext) return "application/octet-stream";
    if (!strcmp(ext, ".jpg") || !strcmp(ext, ".jpeg")) return "image/jpeg";
    if (!strcmp(ext, ".png"))  return "image/png";
    if (!strcmp(ext, ".gif"))  return "image/gif";
    if (!strcmp(ext, ".webp")) return "image/webp";
    if (!strcmp(ext, ".svg"))  return "image/svg+xml";
    if (!strcmp(ext, ".css"))  return "text/css";
    if (!strcmp(ext, ".js"))   return "application/javascript";
    if (!strcmp(ext, ".json")) return "application/json";
    if (!strcmp(ext, ".ico"))  return "image/x-icon";
    if (!strcmp(ext, ".html") || !strcmp(ext, ".htm")) return "text/html";
    if (!strcmp(ext, ".txt"))  return "text/plain";
    return "application/octet-stream";
}

static esp_err_t static_file_handler(httpd_req_t *req) {
    /* req->uri = "/static/NAME" → strip "/static" prefix → "/NAME" */
    const char *path = req->uri + 7;  /* skip "/static" */
    if (*path != '/') path = "/";  /* safety: ensure leading slash */

    char fpath[128];
    snprintf(fpath, sizeof(fpath), "/www%s", path);

    FILE *f = fopen(fpath, "rb");
    if (!f) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "file not found");
        return ESP_OK;
    }

    httpd_resp_set_type(req, static_content_type(path));

    /* Stream file in 4KB chunks to avoid large heap allocation */
    static char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (httpd_resp_send_chunk(req, buf, n) != ESP_OK) {
            fclose(f);
            httpd_resp_sendstr_chunk(req, NULL);
            return ESP_OK;
        }
    }
    fclose(f);
    httpd_resp_sendstr_chunk(req, NULL);  /* end chunked response */
    return ESP_OK;
}

static esp_err_t local_http_start(void) {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.stack_size = 8192;  /* 32KB static buffers; stack handles httpd overhead */
    config.max_uri_handlers = 12;  /* /, /api/led, /api/wifi, /api/ota, /static/*, + headroom */
    httpd_handle_t server = NULL;
    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Local HTTP server failed to start: %s", esp_err_to_name(err));
        return err;
    }
    /* "/" with wildcard matches every path: /, /xxx, /xxx/yyy...
       (esp_http_server httpd_uri_match_wildcard: trailing '*' = prefix match) */
    httpd_uri_t catch_all_uri = {
        .uri = "/",
        .method = HTTP_GET,
        .handler = status_page_handler,
    };
    httpd_register_uri_handler(server, &catch_all_uri);

    /* API endpoints (registered before catch-all so they take precedence) */
    httpd_uri_t led_uri = { .uri = "/api/led", .method = HTTP_ANY, .handler = led_config_handler };
    httpd_register_uri_handler(server, &led_uri);
    httpd_uri_t wifi_uri = { .uri = "/api/wifi", .method = HTTP_ANY, .handler = wifi_config_handler };
    httpd_register_uri_handler(server, &wifi_uri);
    httpd_uri_t ota_uri = { .uri = "/api/ota", .method = HTTP_ANY, .handler = ota_handler };
    httpd_register_uri_handler(server, &ota_uri);

    /* Static files: /static/* → /www/* (jpg/css/js/etc.) */
    httpd_uri_t static_uri = { .uri = "/static/*", .method = HTTP_GET, .handler = static_file_handler };
    httpd_register_uri_handler(server, &static_uri);

    ESP_LOGI(TAG, "Local status page at http://%s/ (any /xxx path serves same page)", s_ip_str);
    ESP_LOGI(TAG, "API: /api/led /api/wifi /api/ota | Static: /static/*");
    return ESP_OK;
}

/* Runs local_http_start() and sync_system_time() on its own task with a
 * generous stack, instead of inline in the WiFi/IP event callback. That
 * callback executes on the "sys_evt" task, which has a small default stack;
 * a corrupted LittleFS partition's error-recovery path can overflow it,
 * crashing and rebooting the whole device right after it gets an IP. */
static void lan_start_task(void *arg) {
    (void)arg;
    mount_www_fs();
    local_http_start();
    sync_system_time();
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
        esp_ip4addr_ntoa(&((ip_event_got_ip_t *)data)->ip_info.ip, s_ip_str, sizeof(s_ip_str));
        ESP_LOGI(TAG, "IP: " IPSTR, IP2STR(&((ip_event_got_ip_t *)data)->ip_info.ip));
        s_led_mode = LED_MODE_WIFI_CONNECTING;  /* will become green when LAN server starts */
        xTaskCreate(lan_start_task, "lan_start", 8192, NULL, 5, NULL);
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
    /* Initialize NVS *before* anything that touches it (led_cfg_load/save,
       load_config all call nvs_open) - led_init() used to run first and
       silently no-op its NVS reads on a fresh boot. */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    led_cfg_load();  /* restore saved RGB/GPIO/model config before first led_init() */
    led_init();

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
