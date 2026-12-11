#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "lwip/inet.h" /* htonl(): طريقة مضمونة التوافق لبناء عنوان IPv4 بدل أي ماكرو خاص بـ esp_netif قد يختلف بين الإصدارات */
#include "wifi_manager.h"
#include "storage.h"
#include "dns_server.h"

static const char *TAG = "wifi_mgr";
const char *WIFI_AP_IP = "192.168.4.1";

static esp_netif_t *s_ap_netif = NULL;
static esp_netif_t *s_sta_netif = NULL;

/* ---------- حالة الاتصال (آلة حالات صريحة بدل الأعلام المبعثرة) ---------- */
typedef enum { ST_SETUP_MODE, ST_CONNECTING, ST_CONNECTED } conn_state_t;
static volatile conn_state_t s_state = ST_SETUP_MODE;

static char s_sta_ip[16] = "0.0.0.0";
static int s_retry_count = 0;
#define WIFI_MAX_RETRY 10
#define RECONNECT_DELAY_US (1500 * 1000) /* 1.5 ثانية بدون حجب أي مهمة */

static esp_timer_handle_t s_reconnect_timer;

/* ---------- ذاكرة تخزين مؤقت لنتائج البحث عن الشبكات (Scan) ----------
   static وليست على المكدس: تمنع فيضان مكدس أي مهمة تستدعيها، وتسمح
   بإرجاع النتيجة فوراً دون حجب خادم الويب أثناء البحث الفعلي. */
#define MAX_SCAN_RECORDS 15
static wifi_ap_record_t s_scan_records[MAX_SCAN_RECORDS];
static char s_scan_json[1024] = "[]";
static SemaphoreHandle_t s_scan_mutex;
static volatile bool s_scan_in_progress = false;

/* ---------- تطبيق أقصى إعدادات أداء ممكنة على الشريحة، مع فصل الهدف لكل واجهة ----------
   STA (الاتصال بالراوتر البعيد): نُعطي الأولوية لـ"المدى والالتقاط" لأن هذا
   الرابط هو الذي يحتاج الوصول لمسافات بعيدة. HT20 أفضل من HT40 هنا لأن
   حساسية الاستقبال (receiver sensitivity) على عرض نطاق أضيق أعلى بعدة dB،
   وهذا ما يحدد فعلياً "قدرة الالتقاط من مسافة بعيدة" حسب مواصفات شريحة
   ESP32 (حساسية ‑97dBm عند معدلات 802.11b المنخفضة مقابل ‑73dBm عند أعلى
   معدلات OFDM) — عرض نطاق أضيق + معدل بيانات متكيف تلقائياً = مدى أكبر.

   AP (بث الإشارة للعملاء القريبين عادة): نُعطي الأولوية لـ"السرعة القصوى"
   عبر HT40 لأن مسافة العملاء من ESP32 غالباً قصيرة ولا تحتاج هذه الميزة. */
static void apply_speed_tuning(void)
{
    esp_wifi_set_ps(WIFI_PS_NONE); /* إيقاف توفير الطاقة: أهم عامل لتقليل زمن الاستجابة ولرفع حساسية الاستقبال */

    esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);
    esp_wifi_set_protocol(WIFI_IF_AP,  WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);

    esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20); /* مدى أبعد لالتقاط الراوتر */
    esp_wifi_set_bandwidth(WIFI_IF_AP,  WIFI_BW_HT40); /* سرعة أعلى للعملاء القريبين */

    esp_wifi_set_max_tx_power(84); /* أقصى طاقة إرسال مسموح بها فعلياً على هذه الشريحة (20 dBm) */
}

/* ---------- DNS: التبديل بين وضع "بوابة أسيرة" ووضع "اتصال حقيقي" ----------
   هذا هو إصلاح الخطأ الأهم: طالما DNS يُجاب دائماً بـ IP الجهاز نفسه،
   فلن يعمل الإنترنت أبداً للأجهزة المتصلة حتى لو نجح NAT. */
static void switch_dns_to_self(void)
{
    /* 192.168.4.1 بصيغة uint32 مباشرة (بدل تحويل نص) لتفادي أي اعتماد على
       دوال تحويل قد تختلف توفرها بين إصدارات ESP-IDF */
    esp_netif_dns_info_t dns = {0};
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = htonl((192UL << 24) | (168UL << 16) | (4UL << 8) | 1UL);

    esp_netif_dhcps_stop(s_ap_netif);
    esp_netif_set_dns_info(s_ap_netif, ESP_NETIF_DNS_MAIN, &dns);
    esp_netif_dhcps_start(s_ap_netif);

    dns_server_start(); /* يبدأ (أو يعيد بدء) اعتراض DNS الكامل لتفعيل البوابة الأسيرة */
}

static void switch_dns_to_internet(void)
{
    dns_server_stop(); /* نوقف الاعتراض فوراً وإلا بقيت كل الأسماء تُحل إلى 192.168.4.1 */

    esp_netif_dns_info_t dns = {0};
    /* نحاول أولاً استخدام نفس DNS الذي أعطانا إياه الراوتر الحقيقي */
    if (esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns) != ESP_OK ||
        dns.ip.u_addr.ip4.addr == 0) {
        /* احتياط موثوق إن تعذر ذلك: Google Public DNS */
        dns.ip.type = ESP_IPADDR_TYPE_V4;
        dns.ip.u_addr.ip4.addr = htonl((8UL << 24) | (8UL << 16) | (8UL << 8) | 8UL);
    }

    esp_netif_dhcps_stop(s_ap_netif);
    esp_netif_set_dns_info(s_ap_netif, ESP_NETIF_DNS_MAIN, &dns);
    esp_netif_dhcps_start(s_ap_netif);
}

/* ---------- تفعيل NAT الفعلي (NAPT) بمجرد الاتصال بالإنترنت ---------- */
static void enable_napt(void)
{
    esp_err_t err = esp_netif_napt_enable(s_ap_netif);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "فشل تفعيل NAT: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "تم تفعيل NAT بنجاح — الأجهزة المتصلة بالـ ESP32 الآن تخرج فعلياً للإنترنت");
    }
}

/* ---------- بناء إعدادات STA في مكان واحد فقط (يمنع تضارب الإعدادات) ---------- */
static void build_sta_config(wifi_config_t *out, const char *ssid, const char *pass)
{
    memset(out, 0, sizeof(*out));
    strncpy((char *)out->sta.ssid, ssid, sizeof(out->sta.ssid) - 1);
    strncpy((char *)out->sta.password, pass, sizeof(out->sta.password) - 1);
    out->sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    out->sta.threshold.authmode = WIFI_AUTH_OPEN; /* يسمح بالاتصال بأي نوع تشفير (حتى شبكات قديمة) */
    /* إصلاح خطأ حقيقي: الحقل يُصفَّر افتراضياً إلى 0 dBm، وبما أن كل الشبكات
       الحقيقية إشارتها سالبة (مثل -60dBm)، فإن تركه صفراً قد يمنع الاتصال
       بأي شبكة فعلية. -127 يعني "اقبل أي قوة إشارة تقريباً". */
    out->sta.threshold.rssi = -127;
}

/* ---------- معالج تأخير إعادة الاتصال (غير حاجز، يعمل من مؤقت وليس من event task) ---------- */
static void reconnect_timer_cb(void *arg)
{
    esp_wifi_connect();
}

static void build_scan_json_locked(void)
{
    uint16_t num = MAX_SCAN_RECORDS;
    esp_wifi_scan_get_ap_records(&num, s_scan_records);

    size_t off = 0;
    off += snprintf(s_scan_json + off, sizeof(s_scan_json) - off, "[");
    for (int i = 0; i < num && off < sizeof(s_scan_json) - 80; i++) {
        if (i > 0) off += snprintf(s_scan_json + off, sizeof(s_scan_json) - off, ",");
        off += snprintf(s_scan_json + off, sizeof(s_scan_json) - off,
            "{\"ssid\":\"%s\",\"rssi\":%d,\"secure\":%s}",
            (char *)s_scan_records[i].ssid, s_scan_records[i].rssi,
            s_scan_records[i].authmode == WIFI_AUTH_OPEN ? "false" : "true");
    }
    snprintf(s_scan_json + off, sizeof(s_scan_json) - off, "]");
}

static void event_handler(void *arg, esp_event_base_t event_base,
                           int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT) {
        switch (event_id) {
        case WIFI_EVENT_STA_START:
            /* لا تحاول الاتصال إن لم تكن هناك شبكة محفوظة أصلاً (يمنع خطأ
               esp_wifi_connect() الصامت على إعدادات STA فارغة) */
            if (strlen(storage_get()->sta_ssid) > 0) {
                s_state = ST_CONNECTING;
                esp_wifi_connect();
            } else {
                s_state = ST_SETUP_MODE;
            }
            break;

        case WIFI_EVENT_STA_DISCONNECTED: {
            bool was_connected = (s_state == ST_CONNECTED);
            strcpy(s_sta_ip, "0.0.0.0");

            if (s_retry_count < WIFI_MAX_RETRY) {
                s_retry_count++;
                s_state = ST_CONNECTING;
                ESP_LOGW(TAG, "انقطع الاتصال، إعادة محاولة %d/%d خلال 1.5 ثانية (غير حاجزة)",
                          s_retry_count, WIFI_MAX_RETRY);
                /* إصلاح خطأ حقيقي: لا نستخدم vTaskDelay هنا أبداً، لأن هذا
                   يُجمّد مهمة نظام الأحداث بالكامل (يوقف DNS والخادم مؤقتاً). */
                esp_timer_start_once(s_reconnect_timer, RECONNECT_DELAY_US);
            } else {
                ESP_LOGW(TAG, "تعذر الاتصال بعد %d محاولات، العودة لوضع الإعداد (بوابة أسيرة)",
                          WIFI_MAX_RETRY);
                s_state = ST_SETUP_MODE;
                if (was_connected) {
                    /* كان متصلاً وانقطع فعلياً (ليس مجرد تهيئة أولى) -> أعد تفعيل البوابة */
                    switch_dns_to_self();
                }
            }
            break;
        }

        case WIFI_EVENT_AP_STACONNECTED:
            ESP_LOGI(TAG, "جهاز جديد اتصل بنقطة البث");
            break;

        case WIFI_EVENT_SCAN_DONE:
            if (xSemaphoreTake(s_scan_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
                build_scan_json_locked();
                xSemaphoreGive(s_scan_mutex);
            }
            s_scan_in_progress = false;
            break;

        default:
            break;
        }
    } else if (event_base == IP_EVENT) {
        if (event_id == IP_EVENT_STA_GOT_IP) {
            ip_event_got_ip_t *evt = (ip_event_got_ip_t *)event_data;
            snprintf(s_sta_ip, sizeof(s_sta_ip), IPSTR, IP2STR(&evt->ip_info.ip));
            s_state = ST_CONNECTED;
            s_retry_count = 0;
            ESP_LOGI(TAG, "تم الاتصال بالإنترنت، IP = %s", s_sta_ip);

            /* إصلاح حرج إضافي: في وضع APSTA توجد واجهتا شبكة معاً (AP وSTA)،
               ويجب تحديد STA صراحةً كواجهة المسار الافتراضي (default route)
               وإلا فقد لا تعرف حزم عملاء الـ AP الممرَّرة طريقها فعلياً
               للخروج عبر الإنترنت حتى مع نجاح الاتصال وتفعيل NAT. */
            esp_netif_set_default_netif(s_sta_netif);

            apply_speed_tuning();
            switch_dns_to_internet(); /* يوقف اعتراض DNS ويفتح إنترنت حقيقي */
            enable_napt();
        }
    }
}

/* يُضبط مرة واحدة عند الإقلاع عبر select_best_ap_channel() */
static uint8_t s_ap_channel = 6;

/* ---------- اختيار أفضل قناة AP تلقائياً (الأقل ازدحاماً من بين 1/6/11) ----------
   يستغل قدرة شريحة الواي فاي على مسح كامل الطيف قبل البث؛ تقليل التداخل مع
   شبكات الجيران يرفع الإنتاجية الفعلية أكثر من أي ضبط برمجي آخر في بيئة مزدحمة.
   يُنفَّذ مرة واحدة فقط عند الإقلاع (STA مؤقت قبل تفعيل APSTA)، فلا يؤثر على
   أي اتصال نشط لاحقاً. */
static uint8_t select_best_ap_channel(void)
{
    const uint8_t candidates[3] = {1, 6, 11}; /* القنوات الوحيدة غير المتداخلة على 2.4GHz */
    int count[3] = {0, 0, 0};
    uint8_t best = 6;

    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) return best;
    if (esp_wifi_start() != ESP_OK) return best;

    wifi_scan_config_t scan_cfg = { .show_hidden = false };
    if (esp_wifi_scan_start(&scan_cfg, true) == ESP_OK) { /* حجب لمرة واحدة فقط عند الإقلاع، مقبول */
        uint16_t num = MAX_SCAN_RECORDS;
        esp_wifi_scan_get_ap_records(&num, s_scan_records);
        for (int i = 0; i < num; i++) {
            for (int c = 0; c < 3; c++) {
                if (s_scan_records[i].primary == candidates[c]) count[c]++;
            }
        }
        int min_idx = 0;
        for (int c = 1; c < 3; c++) if (count[c] < count[min_idx]) min_idx = c;
        best = candidates[min_idx];
        ESP_LOGI(TAG, "فحص الطيف: قناة 1=%d شبكة، 6=%d شبكة، 11=%d شبكة -> اختيار القناة %d",
                  count[0], count[1], count[2], best);
    } else {
        ESP_LOGW(TAG, "تعذر فحص الطيف، سيُستخدم القناة الافتراضية 6");
    }

    esp_wifi_stop(); /* سنعيد التشغيل لاحقاً في وضع APSTA بالقناة المختارة */
    return best;
}

static void start_ap(const router_config_t *cfg)
{
    wifi_config_t ap_config = { 0 };
    strncpy((char *)ap_config.ap.ssid, cfg->ap_ssid, sizeof(ap_config.ap.ssid) - 1);
    ap_config.ap.ssid_len = strlen(cfg->ap_ssid);
    ap_config.ap.channel = s_ap_channel; /* مُختارة تلقائياً مرة واحدة عند الإقلاع (انظر select_best_ap_channel) */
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

    wifi_config_t sta_config;
    build_sta_config(&sta_config, ssid, pass);

    s_retry_count = 0;
    s_state = ST_CONNECTING;

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_config));
    esp_wifi_disconnect();
    return esp_wifi_connect();
}

void wifi_manager_forget_sta(void)
{
    storage_forget_sta();
    s_retry_count = WIFI_MAX_RETRY; /* يمنع أي محاولة إعادة اتصال تلقائية معلّقة */
    s_state = ST_SETUP_MODE;
    esp_wifi_disconnect();
    switch_dns_to_self();
    strcpy(s_sta_ip, "0.0.0.0");
    ESP_LOGI(TAG, "تم نسيان الشبكة المحفوظة، الجهاز بوضع الإعداد الآن");
}

bool wifi_manager_is_connected(void)
{
    return s_state == ST_CONNECTED;
}

void wifi_manager_status_json(char *buf, size_t buf_len)
{
    const router_config_t *cfg = storage_get();
    wifi_ap_record_t ap_info;
    int8_t rssi = 0;
    bool connected = (s_state == ST_CONNECTED);
    if (connected && esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
        rssi = ap_info.rssi;
    }
    snprintf(buf, buf_len,
        "{\"connected\":%s,\"ip\":\"%s\",\"rssi\":%d,\"sta_ssid\":\"%s\",\"ap_ssid\":\"%s\"}",
        connected ? "true" : "false", s_sta_ip, rssi, cfg->sta_ssid, cfg->ap_ssid);
}

void wifi_manager_scan_json(char *buf, size_t buf_len)
{
    /* يعيد فوراً آخر نتيجة متوفرة (حتى لو فارغة أول مرة) دون أي حجب */
    if (xSemaphoreTake(s_scan_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        strncpy(buf, s_scan_json, buf_len - 1);
        buf[buf_len - 1] = '\0';
        xSemaphoreGive(s_scan_mutex);
    } else {
        strncpy(buf, "[]", buf_len - 1);
    }

    /* يطلق بحثاً جديداً في الخلفية لتحديث الذاكرة المؤقتة للمرة القادمة
       (غير حاجز: esp_wifi_scan_start بالوسيط false).
       إطالة زمن المسح النشط على كل قناة (active dwell time) يرفع فعلياً فرصة
       التقاط شبكات بعيدة/ضعيفة الإشارة (الحزمة الدليلية Beacon لشبكة بعيدة
       قد تحتاج وقتاً أطول على نفس القناة لتُلتقط بثبات) — مقابل بحث أبطأ
       قليلاً، وهو تنازل مقبول لأن هذا المسح غير حاجز أصلاً. */
    if (!s_scan_in_progress) {
        wifi_scan_config_t scan_cfg = {
            .show_hidden = false,
            .scan_type = WIFI_SCAN_TYPE_ACTIVE,
            .scan_time.active.min = 150,
            .scan_time.active.max = 400,
        };
        if (esp_wifi_scan_start(&scan_cfg, false) == ESP_OK) {
            s_scan_in_progress = true;
        }
    }
}

void wifi_manager_init(void)
{
    router_config_t cfg;
    storage_init(&cfg);

    s_scan_mutex = xSemaphoreCreateMutex();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_ap_netif = esp_netif_create_default_wifi_ap();
    s_sta_netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init_cfg));

    /* فحص سريع للطيف قبل تسجيل أي معالج أحداث (لتفادي أي تعارض مع آلة الحالات
       الرئيسية)؛ يُشغّل الراديو مؤقتاً STA فقط ثم يوقفه ليبدأ التسلسل الطبيعي بعده */
    s_ap_channel = select_best_ap_channel();

    const esp_timer_create_args_t timer_args = {
        .callback = &reconnect_timer_cb,
        .name = "wifi_reconnect"
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &s_reconnect_timer));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &event_handler, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    start_ap(&cfg);

    if (strlen(cfg.sta_ssid) > 0) {
        wifi_config_t sta_config;
        build_sta_config(&sta_config, cfg.sta_ssid, cfg.sta_pass);
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_config));
    }

    ESP_ERROR_CHECK(esp_wifi_start());
    apply_speed_tuning();

    /* إصلاح ترتيب مهم: نضبط DNS/DHCP بعد esp_wifi_start() لا قبله، لأن واجهة
       AP يجب أن تكون فعلياً "Up" حتى يعمل إيقاف/تشغيل خادم DHCP الداخلي بشكل
       صحيح. وضع الإعداد الافتراضي عند الإقلاع: البوابة الأسيرة مفعّلة حتى
       ينجح الاتصال (أو تلقائياً عند نجاح STA سيُستبدل عبر switch_dns_to_internet). */
    switch_dns_to_self();

    ESP_LOGI(TAG, "نقطة البث جاهزة: %s  |  العنوان: %s", cfg.ap_ssid, WIFI_AP_IP);
}
