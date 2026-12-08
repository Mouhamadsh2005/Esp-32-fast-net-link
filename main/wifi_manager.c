#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "wifi_manager.h"
#include "storage.h"

static const char *TAG = "wifi_mgr";
const char *WIFI_AP_IP = "192.168.4.1";

static esp_netif_t *s_ap_netif = NULL;
static esp_netif_t *s_sta_netif = NULL;

static volatile bool s_sta_connected = false;
static char s_sta_ip[16] = "0.0.0.0";
static int s_retry_count = 0;
#define WIFI_MAX_RETRY 10

/* ---------- تطبيق أقصى إعدادات أداء ممكنة على الشريحة ---------- */
static void apply_speed_tuning(void)
{
    /* إيقاف توفير الطاقة تماماً: أهم نقطة لتقليل زمن الاستجابة ورفع الإنتاجية */
    esp_wifi_set_ps(WIFI_PS_NONE);

    /* تفعيل أعلى بروتوكول مدعوم (802.11b/g/n) على الواجهتين */
    esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);
    esp_wifi_set_protocol(WIFI_IF_AP,  WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);

    /* عرض نطاق 20 ميجاهرتز هو الأكثر استقراراً على 2.4GHz (40 يسبب تداخلاً أسوأ في أغلب البيئات) */
    esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20);
    esp_wifi_set_bandwidth(WIFI_IF_AP,  WIFI_BW_HT20);

    /* أقصى طاقة إرسال مسموح بها (20 dBm) لأفضل مدى وأقل أخطاء إعادة إرسال */
    esp_wifi_set_max_tx_power(84);
}

/* ---------- تفعيل NAT الفعلي (NAPT) بمجرد الاتصال بالإنترنت ---------- */
static void enable_napt(void)
{
    if (s_ap_netif == NULL) return;
    esp_err_t err = esp_netif_napt_enable(s_ap_netif);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "فشل تفعيل NAPT: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "تم تفعيل NAT بنجاح — الأجهزة المتصلة بالـ ESP32 الآن تخرج فعلياً للإنترنت");
    }
}

static void event_handler(void *arg, esp_event_base_t event_base,
                           int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT) {
        switch (event_id) {
        case WIFI_EVENT_STA_START:
            esp_wifi_connect();
            break;
        case WIFI_EVENT_STA_DISCONNECTED: {
            s_sta_connected = false;
            strcpy(s_sta_ip, "0.0.0.0");
            if (s_retry_count < WIFI_MAX_RETRY) {
                s_retry_count++;
                ESP_LOGW(TAG, "انقطع الاتصال، إعادة محاولة %d/%d", s_retry_count, WIFI_MAX_RETRY);
                vTaskDelay(pdMS_TO_TICKS(1500));
                esp_wifi_connect();
            } else {
                ESP_LOGW(TAG, "تعذر الاتصال بالشبكة المحفوظة، بانتظار إعداد جديد عبر صفحة الويب");
            }
            break;
        }
        case WIFI_EVENT_AP_STACONNECTED:
            ESP_LOGI(TAG, "جهاز جديد اتصل بنقطة البث");
            break;
        default:
            break;
        }
    } else if (event_base == IP_EVENT) {
        if (event_id == IP_EVENT_STA_GOT_IP) {
            ip_event_got_ip_t *evt = (ip_event_got_ip_t *)event_data;
            snprintf(s_sta_ip, sizeof(s_sta_ip), IPSTR, IP2STR(&evt->ip_info.ip));
            s_sta_connected = true;
            s_retry_count = 0;
            ESP_LOGI(TAG, "تم الاتصال بالإنترنت، IP = %s", s_sta_ip);
            apply_speed_tuning();
            enable_napt();
        }
    }
}

static void start_ap(const router_config_t *cfg)
{
    wifi_config_t ap_config = { 0 };
    strncpy((char *)ap_config.ap.ssid, cfg->ap_ssid, sizeof(ap_config.ap.ssid) - 1);
    ap_config.ap.ssid_len = strlen(cfg->ap_ssid);
    ap_config.ap.channel = 6;
    ap_config.ap.max_connection = 8;
    ap_config.ap.authmode = (strlen(cfg->ap_pass) >= 8) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    strncpy((char *)ap_config.ap.password, cfg->ap_pass, sizeof(ap_config.ap.password) - 1);
    ap_config.ap.beacon_interval = 100;

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
}

esp_err_t wifi_manager_set_ap(const char *ssid, const char *pass)
{
    esp_err_t err = storage_save_ap(ssid, pass);
    if (err != ESP_OK) return err;
    start_ap(storage_get());
    return ESP_OK;
}

esp_err_t wifi_manager_connect_sta(const char *ssid, const char *pass)
{
    esp_err_t err = storage_save_sta(ssid, pass);
    if (err != ESP_OK) return err;

    wifi_config_t sta_config = { 0 };
    strncpy((char *)sta_config.sta.ssid, ssid, sizeof(sta_config.sta.ssid) - 1);
    strncpy((char *)sta_config.sta.password, pass, sizeof(sta_config.sta.password) - 1);
    sta_config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    sta_config.sta.threshold.authmode = WIFI_AUTH_OPEN;

    s_retry_count = 0;
    s_sta_connected = false;

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_config));
    esp_wifi_disconnect();
    return esp_wifi_connect();
}

bool wifi_manager_is_connected(void)
{
    return s_sta_connected;
}

void wifi_manager_status_json(char *buf, size_t buf_len)
{
    const router_config_t *cfg = storage_get();
    wifi_ap_record_t ap_info;
    int8_t rssi = 0;
    if (s_sta_connected && esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
        rssi = ap_info.rssi;
    }
    snprintf(buf, buf_len,
        "{\"connected\":%s,\"ip\":\"%s\",\"rssi\":%d,\"sta_ssid\":\"%s\",\"ap_ssid\":\"%s\"}",
        s_sta_connected ? "true" : "false", s_sta_ip, rssi, cfg->sta_ssid, cfg->ap_ssid);
}

void wifi_manager_scan_json(char *buf, size_t buf_len)
{
    wifi_scan_config_t scan_cfg = { .show_hidden = false };
    esp_wifi_scan_start(&scan_cfg, true);

    uint16_t num = 20;
    wifi_ap_record_t records[20];
    esp_wifi_scan_get_ap_records(&num, records);

    size_t off = 0;
    off += snprintf(buf + off, buf_len - off, "[");
    for (int i = 0; i < num && off < buf_len - 80; i++) {
        if (i > 0) off += snprintf(buf + off, buf_len - off, ",");
        off += snprintf(buf + off, buf_len - off,
            "{\"ssid\":\"%s\",\"rssi\":%d,\"secure\":%s}",
            (char *)records[i].ssid, records[i].rssi,
            records[i].authmode == WIFI_AUTH_OPEN ? "false" : "true");
    }
    snprintf(buf + off, buf_len - off, "]");
}

void wifi_manager_init(void)
{
    router_config_t cfg;
    storage_init(&cfg);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_ap_netif = esp_netif_create_default_wifi_ap();
    s_sta_netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init_cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &event_handler, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    start_ap(&cfg);

    if (strlen(cfg.sta_ssid) > 0) {
        wifi_config_t sta_config = { 0 };
        strncpy((char *)sta_config.sta.ssid, cfg.sta_ssid, sizeof(sta_config.sta.ssid) - 1);
        strncpy((char *)sta_config.sta.password, cfg.sta_pass, sizeof(sta_config.sta.password) - 1);
        sta_config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_config));
    }

    ESP_ERROR_CHECK(esp_wifi_start());
    apply_speed_tuning();

    ESP_LOGI(TAG, "نقطة البث جاهزة: %s  |  العنوان: %s", cfg.ap_ssid, WIFI_AP_IP);
}
