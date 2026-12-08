#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

void wifi_manager_init(void);

/* يحفظ بيانات شبكة الإنترنت الجديدة ويعيد الاتصال بها فوراً (غير حاجز/non-blocking) */
esp_err_t wifi_manager_connect_sta(const char *ssid, const char *pass);

/* يمسح الشبكة المحفوظة ويعيد الجهاز لوضع الإعداد (البوابة الأسيرة) */
void wifi_manager_forget_sta(void);

/* يغيّر اسم/كلمة مرور نقطة البث (AP) ويطبّقها فوراً */
esp_err_t wifi_manager_set_ap(const char *ssid, const char *pass);

bool wifi_manager_is_connected(void);

/* يملأ buf بنص JSON يصف حالة الاتصال الحالية (غير حاجز) */
void wifi_manager_status_json(char *buf, size_t buf_len);

/* يعيد آخر نتيجة بحث متاحة فوراً (من ذاكرة تخزين مؤقت) ويطلق بحثاً جديداً
   في الخلفية بشكل غير حاجز — لا يُجمّد خادم الويب أبداً */
void wifi_manager_scan_json(char *buf, size_t buf_len);

/* عنوان الـ IP الخاص بنقطة البث (ثابت دائماً 192.168.4.1) */
extern const char *WIFI_AP_IP;
