#include "esp_log.h"
#include "wifi_manager.h"
#include "web_server.h"

static const char *TAG = "main";

/* ملاحظة: أُزيلت ميزة mDNS (esp32router.local) عمداً. في ESP-IDF v5.x مكوّن mdns
   لم يعد مُدمجاً داخل IDF، بل يُجلب من سجل المكوّنات عبر idf_component.yml،
   وهذا يضيف اعتمادية خارجية غير مضمونة التوافق دون اختبار فعلي. بما أن أولوية
   هذا الإصدار هي ضمان نجاح `idf.py build` في CI، تم الإبقاء فقط على الوصول
   المضمون 100% عبر 192.168.4.1. يمكن إضافة mDNS لاحقاً بأمان بعد تأكيد توافق
   إصدار المكوّن مع ESP-IDF المستخدم فعلياً. */

void app_main(void)
{
    ESP_LOGI(TAG, "بدء تشغيل ESP32 Fast Router...");

    wifi_manager_init();   /* يهيئ NVS + الواي فاي (AP+STA) + اختيار أفضل قناة + NAPT عند الاتصال */
    web_server_start();    /* يشغّل خادم DNS (بوابة أسيرة) + خادم HTTP (صفحة الإعداد) */

    ESP_LOGI(TAG, "الجهاز جاهز. اتصل بشبكة ESP32-FastRouter وافتح 192.168.4.1");
}
