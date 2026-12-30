#include "hue_ssdp.h"

#include <stdatomic.h>
#include <string.h>

#include "device.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hue.h"
#include "lwip/sockets.h"
#include "wifi_manager.h"

static const char *TAG = "hue";
static atomic_bool s_running;

/* A multicast membership belongs to an address, so there is a new socket whenever the address changes. */
static int open_socket(const char *ip)
{
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return -1;
    int yes = 1;
    struct timeval tv = {.tv_sec = 1};
    struct sockaddr_in any = {.sin_family = AF_INET, .sin_port = htons(1900), .sin_addr.s_addr = htonl(INADDR_ANY)};
    struct ip_mreq group = {.imr_multiaddr.s_addr = inet_addr("239.255.255.250"), .imr_interface.s_addr = inet_addr(ip)};
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0 &&
        bind(sock, (struct sockaddr *)&any, sizeof(any)) == 0 &&
        setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &group, sizeof(group)) == 0)
        return sock;
    ESP_LOGW(TAG, "cannot listen: errno %d", errno);
    close(sock);
    return -1;
}

static void task(void *arg)
{
    static char in[512], out[512]; /* there is only ever one such task */
    int sock = -1;
    char ip[16] = "";
    ESP_LOGI(TAG, "discovery on");
    for (;;) {
        while (g_device.hue) {
            wifi_status_t w;
            wifi_status(&w);
            if (sock >= 0 && (!w.connected || strcmp(w.ip, ip) != 0)) {
                close(sock);
                sock = -1;
            }
            if (sock < 0) {
                strlcpy(ip, w.ip, sizeof(ip));
                if (!w.connected || (sock = open_socket(ip)) < 0) {
                    vTaskDelay(pdMS_TO_TICKS(1000));
                    continue;
                }
            }
            struct sockaddr_in from;
            socklen_t flen = sizeof(from);
            int n = recvfrom(sock, in, sizeof(in), 0, (struct sockaddr *)&from, &flen);
            if (n <= 0) continue;
            size_t len = hue_ssdp_reply(in, n, g_device.id, ip, out, sizeof(out));
            if (len) sendto(sock, out, len, 0, (struct sockaddr *)&from, flen);
        }
        if (sock >= 0) close(sock);
        sock = -1;
        atomic_store(&s_running, false);
        /* Switched on again just now? Then either hue_ssdp_update() has started a new task, or we carry on. */
        if (!g_device.hue || atomic_exchange(&s_running, true)) break;
    }
    ESP_LOGI(TAG, "discovery off");
    vTaskDelete(NULL);
}

esp_err_t hue_ssdp_update(void)
{
    if (!g_device.hue || atomic_exchange(&s_running, true)) return ESP_OK;
    if (xTaskCreate(task, "hue_ssdp", 3072, NULL, 3, NULL) == pdPASS) return ESP_OK;
    atomic_store(&s_running, false);
    return ESP_ERR_NO_MEM;
}
