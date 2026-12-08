#include "esp_log.h"
#include "mdns.h"
#include "wifi_manager.h"
#include "web_server.h"

static const char *TAG = "main";

/* يسجّل اسم "esp32router.local" عبر mDNS حتى لا يضطر المستخدم لتذكر 192.168.4.1.
   ملاحظة: يعمل بشكل موثوق على iPhone/Mac/Linux؛ دعم أندرويد لـ mDNS جزئي وقد
   يحتاج تطبيق مساعد، لذا يبقى 192.168.4.1 هو الوصول المضمون على كل الأجهزة. */
static void start_mdns(void)
{
    if (mdns_init() != ESP_OK) {
        ESP_LOGW(TAG, "تعذر تشغيل mDNS، الوصول سيبقى عبر 192.168.4.1 فقط");
        return;
    }
    mdns_hostname_set("esp32router");
    mdns_instance_name_set("ESP32 Fast Router");
    mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    ESP_LOGI(TAG, "mDNS فعّال: يمكن فتح http://esp32router.local أيضاً");
}

void app_main(void)
{
    ESP_LOGI(TAG, "بدء تشغيل ESP32 Fast Router...");

    wifi_manager_init();   /* يهيئ NVS + الواي فاي (AP+STA) + اختيار أفضل قناة + NAPT عند الاتصال */
    start_mdns();          /* وصول اختياري وأسهل عبر esp32router.local */
    web_server_start();    /* يشغّل خادم DNS (بوابة أسيرة) + خادم HTTP (صفحة الإعداد) */

    ESP_LOGI(TAG, "الجهاز جاهز. اتصل بشبكة ESP32-FastRouter وافتح 192.168.4.1");
}
