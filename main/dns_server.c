#include <string.h>
#include <sys/socket.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "esp_log.h"
#include "dns_server.h"

static const char *TAG = "dns_server";
#define DNS_PORT 53

typedef struct __attribute__((packed)) {
    uint16_t id;
    uint16_t flags;
    uint16_t qdcount;
    uint16_t ancount;
    uint16_t nscount;
    uint16_t arcount;
} dns_header_t;

static TaskHandle_t s_task_handle = NULL;
static int s_sock = -1;
static SemaphoreHandle_t s_lock;

static void dns_server_task(void *pvParameters)
{
    char rx_buf[512];
    char tx_buf[512];
    struct sockaddr_in client_addr = {0};
    socklen_t client_len = sizeof(client_addr);

    ESP_LOGI(TAG, "خادم DNS للبوابة الأسيرة يعمل الآن على المنفذ 53");

    while (1) {
        int len = recvfrom(s_sock, rx_buf, sizeof(rx_buf), 0,
                            (struct sockaddr *)&client_addr, &client_len);
        if (len < 0) {
            /* السوكت أُغلق من dns_server_stop -> اخرج من المهمة بهدوء */
            break;
        }
        if (len < (int)sizeof(dns_header_t)) continue;

        dns_header_t *req = (dns_header_t *)rx_buf;
        (void)req;
        memcpy(tx_buf, rx_buf, len);
        dns_header_t *resp = (dns_header_t *)tx_buf;
        resp->flags = htons(0x8180);
        resp->ancount = htons(1);

        int pos = len;
        tx_buf[pos++] = 0xC0; tx_buf[pos++] = 0x0C;       /* مؤشر لاسم الاستعلام */
        tx_buf[pos++] = 0x00; tx_buf[pos++] = 0x01;       /* النوع A */
        tx_buf[pos++] = 0x00; tx_buf[pos++] = 0x01;       /* الصنف IN */
        tx_buf[pos++] = 0x00; tx_buf[pos++] = 0x00;
        tx_buf[pos++] = 0x00; tx_buf[pos++] = 0x3C;       /* TTL = 60s */
        tx_buf[pos++] = 0x00; tx_buf[pos++] = 0x04;       /* طول البيانات = 4 */
        tx_buf[pos++] = 192; tx_buf[pos++] = 168;
        tx_buf[pos++] = 4;   tx_buf[pos++] = 1;           /* 192.168.4.1 */

        sendto(s_sock, tx_buf, pos, 0, (struct sockaddr *)&client_addr, client_len);
    }

    /* ملاحظة: لا نلمس s_task_handle هنا — dns_server_stop() يصفّره بنفسه
       بشكل متزامن قبل إغلاق المقبس، كي تبقى دالة dns_server_stop() غير
       حاجزة تماماً (مهم لأنها تُستدعى من داخل معالج أحداث الواي فاي). */
    vTaskDelete(NULL);
}

void dns_server_start(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_task_handle != NULL) {
        /* يعمل أصلاً، لا داعي لبدء نسخة ثانية */
        xSemaphoreGive(s_lock);
        return;
    }

    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_sock < 0) {
        ESP_LOGE(TAG, "فشل إنشاء مقبس UDP لـ DNS");
        xSemaphoreGive(s_lock);
        return;
    }

    struct sockaddr_in server_addr = {0};
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    server_addr.sin_port = htons(DNS_PORT);

    if (bind(s_sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        ESP_LOGE(TAG, "فشل ربط منفذ DNS 53 (قد يكون قيد الاستخدام)");
        close(s_sock);
        s_sock = -1;
        xSemaphoreGive(s_lock);
        return;
    }

    xTaskCreate(dns_server_task, "dns_server", 4096, NULL, 5, &s_task_handle);
    xSemaphoreGive(s_lock);
}

void dns_server_stop(void)
{
    /* إصلاح مهم: هذه الدالة تُستدعى من داخل معالج أحداث الواي فاي (event
       handler) لحظة نجاح الاتصال بالإنترنت. يجب أن تُنهي عملها فوراً دون
       أي انتظار (vTaskDelay/busy-wait)، وإلا تكرر نفس خطأ "الحجب داخل
       event handler" الذي أصلحناه في منطق إعادة الاتصال. */
    if (s_lock == NULL) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_task_handle == NULL) {
        xSemaphoreGive(s_lock); /* متوقف أصلاً */
        return;
    }

    int sock_to_close = s_sock;
    s_sock = -1;
    s_task_handle = NULL; /* نصفّره هنا بشكل متزامن فوراً، فلا تحتاج المهمة لفعل ذلك */
    xSemaphoreGive(s_lock);

    /* إغلاق السوكت يجعل recvfrom() داخل المهمة يعود فوراً بخطأ فتخرج المهمة
       بنفسها (vTaskDelete(NULL))، دون أن ننتظرها هنا. مقابس UDP لا تدخل
       حالة TIME_WAIT كما في TCP، لذا يمكن لـ dns_server_start() اللاحقة
       إعادة ربط نفس المنفذ فوراً بأمان. */
    if (sock_to_close >= 0) {
        shutdown(sock_to_close, SHUT_RDWR);
        close(sock_to_close);
    }

    ESP_LOGI(TAG, "تم إيقاف اعتراض DNS — الإنترنت الحقيقي مفعّل الآن للأجهزة المتصلة");
}
