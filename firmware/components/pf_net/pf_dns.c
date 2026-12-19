/*
 * Tiny DNS server for the hotspot's captive portal.
 *
 * Every A query gets one answer: the hotspot address (192.168.4.1). Phones
 * then load their "connectivity check" page from us, the HTTP server
 * redirects it to "/", and the OS pops up the setup page by itself.
 * Other query types get an empty answer. Only the hotspot hands out this
 * server (DHCP option), so clients on the router are not affected.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "pf_net.h"
#include "pf_net_priv.h"

static const char *TAG = "pf_dns";

#define DNS_PORT 53
#define MAX_MSG  512

static void dns_task(void *arg)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "socket failed");
        vTaskDelete(NULL);
        return;
    }
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(DNS_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "bind :53 failed");
        close(sock);
        vTaskDelete(NULL);
        return;
    }
    uint32_t ap_ip = inet_addr(PF_NET_AP_IP);   /* network byte order */
    ESP_LOGI(TAG, "captive DNS on :53 -> %s", PF_NET_AP_IP);

    static uint8_t buf[MAX_MSG];
    while (1) {
        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &flen);
        if (n < 12) {
            continue;
        }
        uint16_t qd = (buf[4] << 8) | buf[5];
        if ((buf[2] & 0x80) || qd != 1) {       /* not a query, or not exactly one question */
            continue;
        }
        /* walk the question name */
        int p = 12;
        while (p < n && buf[p] != 0) {
            if ((buf[p] & 0xC0) || p + buf[p] + 1 >= n) {
                p = n;
                break;
            }
            p += buf[p] + 1;
        }
        if (p + 5 > n) {
            continue;
        }
        uint16_t qtype = (buf[p + 1] << 8) | buf[p + 2];
        int end = p + 5;                         /* end of question */

        buf[2] = 0x80 | (buf[2] & 0x01);         /* response, keep RD */
        buf[3] = 0x80;                           /* RA, no error */
        buf[6] = buf[7] = 0;                     /* ancount */
        buf[8] = buf[9] = buf[10] = buf[11] = 0; /* nscount, arcount: drop EDNS */
        int len = end;
        if (qtype == 1 && end + 16 <= MAX_MSG) { /* A */
            buf[7] = 1;
            uint8_t *a = buf + end;
            a[0] = 0xC0; a[1] = 0x0C;            /* name: pointer to the question */
            a[2] = 0x00; a[3] = 0x01;            /* type A */
            a[4] = 0x00; a[5] = 0x01;            /* class IN */
            a[6] = 0; a[7] = 0; a[8] = 0; a[9] = 30;  /* TTL 30 s */
            a[10] = 0; a[11] = 4;
            memcpy(a + 12, &ap_ip, 4);
            len += 16;
        }
        sendto(sock, buf, len, 0, (struct sockaddr *)&from, flen);
    }
}

void pf_dns_start(void)
{
    static bool started;
    if (started) {
        return;
    }
    started = true;
    xTaskCreate(dns_task, "pf_dns", 3072, NULL, 3, NULL);
}
