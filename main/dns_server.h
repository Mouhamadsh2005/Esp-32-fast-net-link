#pragma once

/* يشغّل خادم DNS بسيطاً يحوّل كل الاستعلامات إلى IP الخاص بالـ ESP32
   هذا ما يجعل الهاتف يفتح صفحة الإعداد تلقائياً (Captive Portal) */
void dns_server_start(void);
