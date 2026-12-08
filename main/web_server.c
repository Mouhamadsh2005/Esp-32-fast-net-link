#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <sys/param.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "web_server.h"
#include "wifi_manager.h"

static const char *TAG = "web_server";

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[]   asm("_binary_index_html_end");

/* ---------- فك ترميز URL (application/x-www-form-urlencoded) ---------- */
static void url_decode(char *dst, const char *src)
{
    char a, b;
    while (*src) {
        if (*src == '%' && (a = src[1]) && (b = src[2]) &&
            isxdigit((int)a) && isxdigit((int)b)) {
            a = (a >= 'a') ? a - 'a' + 10 : (a >= 'A') ? a - 'A' + 10 : a - '0';
            b = (b >= 'a') ? b - 'a' + 10 : (b >= 'A') ? b - 'A' + 10 : b - '0';
            *dst++ = 16 * a + b;
            src += 3;
        } else if (*src == '+') {
            *dst++ = ' ';
            src++;
        } else {
            *dst++ = *src++;
        }
    }
    *dst = '\0';
}

static bool extract_field(const char *body, const char *key, char *out, size_t out_len)
{
    char search[32];
    snprintf(search, sizeof(search), "%s=", key);
    const char *p = strstr(body, search);
    if (!p) return false;
    p += strlen(search);
    const char *end = strchr(p, '&');
    size_t raw_len = end ? (size_t)(end - p) : strlen(p);
    if (raw_len >= out_len * 3) raw_len = out_len * 3 - 1;

    char raw[192];
    memcpy(raw, p, raw_len);
    raw[raw_len] = '\0';
    url_decode(out, raw);
    return true;
}

/* ---------- GET / : صفحة الإعداد الرئيسية ---------- */
static esp_err_t root_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_send(req, (const char *)index_html_start,
                     index_html_end - index_html_start);
    return ESP_OK;
}

/* ---------- GET /scan : مسح الشبكات المجاورة ---------- */
static esp_err_t scan_get_handler(httpd_req_t *req)
{
    char buf[1536];
    wifi_manager_scan_json(buf, sizeof(buf));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, buf, strlen(buf));
    return ESP_OK;
}

/* ---------- GET /status : حالة الاتصال الحالية ---------- */
static esp_err_t status_get_handler(httpd_req_t *req)
{
    char buf[256];
    wifi_manager_status_json(buf, sizeof(buf));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, buf, strlen(buf));
    return ESP_OK;
}

/* ---------- POST /connect : حفظ شبكة الإنترنت والاتصال بها ---------- */
static esp_err_t connect_post_handler(httpd_req_t *req)
{
    char body[256] = {0};
    int len = httpd_req_recv(req, body, MIN(req->content_len, sizeof(body) - 1));
    if (len <= 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    body[len] = '\0';

    char ssid[64] = {0};
    char pass[64] = {0};
    extract_field(body, "ssid", ssid, sizeof(ssid));
    extract_field(body, "password", pass, sizeof(pass));

    if (strlen(ssid) == 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "اسم الشبكة مطلوب");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "طلب اتصال جديد بالشبكة: %s", ssid);
    wifi_manager_connect_sta(ssid, pass);

    httpd_resp_set_type(req, "application/json");
    const char *resp = "{\"result\":\"ok\"}";
    httpd_resp_send(req, resp, strlen(resp));
    return ESP_OK;
}

/* ---------- POST /ap_config : تغيير اسم/كلمة مرور نقطة البث الخاصة بالـ ESP32 ---------- */
static esp_err_t ap_config_post_handler(httpd_req_t *req)
{
    char body[256] = {0};
    int len = httpd_req_recv(req, body, MIN(req->content_len, sizeof(body) - 1));
    if (len <= 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    body[len] = '\0';

    char ssid[64] = {0};
    char pass[64] = {0};
    extract_field(body, "ap_ssid", ssid, sizeof(ssid));
    extract_field(body, "ap_pass", pass, sizeof(pass));

    if (strlen(ssid) == 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "اسم شبكة البث مطلوب");
        return ESP_FAIL;
    }
    /* إصلاح أمني: بدون هذا التحقق، كلمة مرور بين 1-7 أحرف كانت تُحوَّل صامتاً
       لشبكة مفتوحة (authmode=OPEN) دون أي تنبيه للمستخدم أن شبكته أصبحت بلا
       حماية فعلياً. الآن نرفض الطلب بوضوح بدل التنفيذ الصامت الخاطئ. */
    size_t pass_len = strlen(pass);
    if (pass_len > 0 && pass_len < 8) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
            "كلمة المرور يجب أن تكون 8 أحرف على الأقل، أو اتركها فارغة لشبكة مفتوحة");
        return ESP_FAIL;
    }

    wifi_manager_set_ap(ssid, pass);

    httpd_resp_set_type(req, "application/json");
    const char *resp = "{\"result\":\"ok\"}";
    httpd_resp_send(req, resp, strlen(resp));
    return ESP_OK;
}

/* ---------- POST /forget : مسح شبكة الإنترنت المحفوظة والعودة لوضع الإعداد ---------- */
static esp_err_t forget_post_handler(httpd_req_t *req)
{
    wifi_manager_forget_sta();
    httpd_resp_set_type(req, "application/json");
    const char *resp = "{\"result\":\"ok\"}";
    httpd_resp_send(req, resp, strlen(resp));
    return ESP_OK;
}

/* ---------- أي رابط آخر غير معروف: إعادة توجيه لصفحة الإعداد (بوابة أسيرة) ---------- */
static esp_err_t captive_redirect_handler(httpd_req_t *req, httpd_err_code_t err)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

void web_server_start(void)
{
    /* ملاحظة: خادم DNS (البوابة الأسيرة) تتحكم به wifi_manager وحدها بحسب
       حالة الاتصال — لا نبدأه هنا كي لا يبقى يعترض كل الأسماء بعد الاتصال. */

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 10;
    config.lru_purge_enable = true;
    /* إصلاح خطر فيضان مكدس: مصفوفات JSON/السكان قد تحتاج أكثر من الافتراضي (4096) */
    config.stack_size = 8192;

    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) != ESP_OK) {
        ESP_LOGE(TAG, "فشل تشغيل خادم الويب");
        return;
    }

    httpd_uri_t root_uri      = { .uri = "/",         .method = HTTP_GET,  .handler = root_get_handler };
    httpd_uri_t scan_uri      = { .uri = "/scan",      .method = HTTP_GET,  .handler = scan_get_handler };
    httpd_uri_t status_uri    = { .uri = "/status",    .method = HTTP_GET,  .handler = status_get_handler };
    httpd_uri_t connect_uri   = { .uri = "/connect",   .method = HTTP_POST, .handler = connect_post_handler };
    httpd_uri_t ap_config_uri = { .uri = "/ap_config",  .method = HTTP_POST, .handler = ap_config_post_handler };
    httpd_uri_t forget_uri    = { .uri = "/forget",    .method = HTTP_POST, .handler = forget_post_handler };

    httpd_register_uri_handler(server, &root_uri);
    httpd_register_uri_handler(server, &scan_uri);
    httpd_register_uri_handler(server, &status_uri);
    httpd_register_uri_handler(server, &connect_uri);
    httpd_register_uri_handler(server, &ap_config_uri);
    httpd_register_uri_handler(server, &forget_uri);

    /* يلتقط روابط فحص الاتصال بالإنترنت من أندرويد/آيفون ويحوّلها لصفحة الإعداد */
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, captive_redirect_handler);

    ESP_LOGI(TAG, "خادم الويب يعمل — افتح http://%s من جهازك", WIFI_AP_IP);
}
