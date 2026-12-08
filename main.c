#include "esp_log.h"
#include "wifi_manager.h"
#include "web_server.h"

static const char *TAG = "main";

void app_main(void)
{
    ESP_LOGI(TAG, "بدء تشغيل ESP32 Fast Router...");

    wifi_manager_init();   /* يهيئ NVS + الواي فاي (AP+STA) + NAPT عند الاتصال */
    web_server_start();    /* يشغّل خادم DNS (بوابة أسيرة) + خادم HTTP (صفحة الإعداد) */

    ESP_LOGI(TAG, "الجهاز جاهز. اتصل بشبكة ESP32-FastRouter وافتح 192.168.4.1");
}
