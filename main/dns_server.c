#include <string.h>
#include <sys/socket.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "esp_log.h"
#include "dns_server.h"

static const char *TAG = "dns_server";
#define DNS_PORT 53

/* نموذج مبسّط لرأس حزمة DNS */
typedef struct __attribute__((packed)) {
    uint16_t id;
    uint16_t flags;
    uint16_t qdcount;
    uint16_t ancount;
    uint16_t nscount;
    uint16_t arcount;
} dns_header_t;

static void dns_server_task(void *pvParameters)
{
    char rx_buf[512];
    char tx_buf[512];
    struct sockaddr_in server_addr = {0}, client_addr = {0};
    socklen_t client_len = sizeof(client_addr);

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "فشل إنشاء مقبس UDP");
        vTaskDelete(NULL);
        return;
    }

    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    server_addr.sin_port = htons(DNS_PORT);

    if (bind(sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        ESP_LOGE(TAG, "فشل ربط منفذ DNS 53");
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "خادم DNS للبوابة الأسيرة يعمل الآن على المنفذ 53");

    while (1) {
        int len = recvfrom(sock, rx_buf, sizeof(rx_buf), 0,
                            (struct sockaddr *)&client_addr, &client_len);
        if (len < (int)sizeof(dns_header_t)) continue;

        dns_header_t *req = (dns_header_t *)rx_buf;
        /* نسخ نفس الاستعلام ثم إضافة إجابة واحدة تشير إلى 192.168.4.1 */
        memcpy(tx_buf, rx_buf, len);
        dns_header_t *resp = (dns_header_t *)tx_buf;
        resp->flags = htons(0x8180); /* استجابة قياسية، بدون أخطاء */
        resp->ancount = htons(1);

        int pos = len;
        /* مؤشر إلى اسم الاستعلام في بداية الرسالة (0xC00C) */
        tx_buf[pos++] = 0xC0;
        tx_buf[pos++] = 0x0C;
        /* النوع A والصنف IN */
        tx_buf[pos++] = 0x00; tx_buf[pos++] = 0x01;
        tx_buf[pos++] = 0x00; tx_buf[pos++] = 0x01;
        /* TTL = 60 ثانية */
        tx_buf[pos++] = 0x00; tx_buf[pos++] = 0x00;
        tx_buf[pos++] = 0x00; tx_buf[pos++] = 0x3C;
        /* طول البيانات = 4 بايت (IPv4) */
        tx_buf[pos++] = 0x00; tx_buf[pos++] = 0x04;
        /* 192.168.4.1 */
        tx_buf[pos++] = 192; tx_buf[pos++] = 168;
        tx_buf[pos++] = 4;   tx_buf[pos++] = 1;

        sendto(sock, tx_buf, pos, 0, (struct sockaddr *)&client_addr, client_len);
    }
}

void dns_server_start(void)
{
    xTaskCreate(dns_server_task, "dns_server", 4096, NULL, 5, NULL);
}
