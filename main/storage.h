#pragma once
#include "esp_err.h"
#include <stddef.h>

#define MAX_SSID_LEN 33
#define MAX_PASS_LEN 65

typedef struct {
    char sta_ssid[MAX_SSID_LEN];
    char sta_pass[MAX_PASS_LEN];
    char ap_ssid[MAX_SSID_LEN];
    char ap_pass[MAX_PASS_LEN];
} router_config_t;

/* يهيئ NVS ويحمّل الإعدادات المحفوظة (أو القيم الافتراضية إن لم توجد) */
esp_err_t storage_init(router_config_t *cfg);

/* يحفظ بيانات شبكة الإنترنت (STA) المراد الاتصال بها */
esp_err_t storage_save_sta(const char *ssid, const char *pass);

/* يحفظ بيانات نقطة البث الخاصة بالـ ESP32 (AP) */
esp_err_t storage_save_ap(const char *ssid, const char *pass);

/* يمسح بيانات شبكة الإنترنت المحفوظة (STA) من الذاكرة الدائمة */
esp_err_t storage_forget_sta(void);

/* يعيد آخر نسخة محمّلة في الذاكرة دون قراءة من الفلاش */
const router_config_t *storage_get(void);
