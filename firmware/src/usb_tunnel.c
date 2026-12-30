#ifdef USB_TUNNEL
#include "usb_tunnel.h"

#include <stdio.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

/* Frame: A5 5A type channel len_lo len_hi payload sum. Host DATA frames are acknowledged one by one, which is the
 * flow control, and repeated when the acknowledgement is late: the high half of the channel byte numbers them. */
#define BAUD 230400
#define CHANNELS 10
#define MAX_PAYLOAD 1024
enum { F_OPEN = 1, F_DATA, F_CLOSE, F_ACK };

static int s_sock[CHANNELS];
static uint8_t s_last[CHANNELS];
static SemaphoreHandle_t s_tx;
static SemaphoreHandle_t s_use[CHANNELS]; /* lwIP cannot close a socket while another task sends on it */

static int null_log(const char *f, va_list a) { return 0; }

static void send_frame(uint8_t type, uint8_t ch, const uint8_t *data, uint16_t len)
{
    uint8_t head[6] = {0xA5, 0x5A, type, ch, len & 0xFF, len >> 8}, sum = type + ch + head[4] + head[5];
    for (int i = 0; i < len; i++) sum += data[i];
    xSemaphoreTake(s_tx, portMAX_DELAY);
    uart_write_bytes(UART_NUM_0, head, 6);
    if (len) uart_write_bytes(UART_NUM_0, data, len);
    uart_write_bytes(UART_NUM_0, &sum, 1);
    xSemaphoreGive(s_tx);
}

static void reader_task(void *arg)
{
    static uint8_t buf[MAX_PAYLOAD];
    for (;;) {
        fd_set set;
        FD_ZERO(&set);
        int max = -1;
        for (int i = 0; i < CHANNELS; i++)
            if (s_sock[i] >= 0) {
                FD_SET(s_sock[i], &set);
                if (s_sock[i] > max) max = s_sock[i];
            }
        struct timeval tv = {.tv_usec = 20000};
        if (max < 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (select(max + 1, &set, NULL, NULL, &tv) <= 0) continue;
        for (int i = 0; i < CHANNELS; i++) {
            int s = s_sock[i];
            if (s < 0 || !FD_ISSET(s, &set)) continue;
            int n = recv(s, buf, sizeof(buf), MSG_DONTWAIT);
            if (n > 0) {
                send_frame(F_DATA, i, buf, n);
            } else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                xSemaphoreTake(s_use[i], portMAX_DELAY);
                s_sock[i] = -1;
                close(s);
                xSemaphoreGive(s_use[i]);
                send_frame(F_CLOSE, i, NULL, 0);
            }
        }
    }
}

static void on_frame(uint8_t type, uint8_t ch, const uint8_t *data, uint16_t len)
{
    uint8_t seq = ch >> 4;
    ch &= 0x0F;
    if (ch >= CHANNELS) return;
    if (type == F_OPEN) {
        struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(80)};
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
            if (s >= 0) close(s);
            send_frame(F_CLOSE, ch, NULL, 0);
            return;
        }
        struct timeval tv = {.tv_sec = 15};
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        s_sock[ch] = s;
        s_last[ch] = 0;
        send_frame(F_ACK, ch, NULL, 0);
    } else if (type == F_DATA && seq == s_last[ch]) {
        send_frame(F_ACK, ch | seq << 4, NULL, 0);
    } else if (type == F_DATA) {
        s_last[ch] = seq;
        xSemaphoreTake(s_use[ch], portMAX_DELAY);
        int s = s_sock[ch];
        while (s >= 0 && len > 0) {
            int n = send(s, data, len, 0);
            if (n <= 0) break; /* the reader task notices and reports the close */
            data += n;
            len -= n;
        }
        xSemaphoreGive(s_use[ch]);
        send_frame(F_ACK, ch | seq << 4, NULL, 0);
    } else if (type == F_CLOSE && s_sock[ch] >= 0) {
        shutdown(s_sock[ch], SHUT_RDWR); /* closed by the reader task */
    }
}

/* False after a pause: the host sends frames in one go, so a gap means we are out of step. */
static bool rx(uint8_t *out, size_t n) { return uart_read_bytes(UART_NUM_0, out, n, pdMS_TO_TICKS(200)) == (int)n; }

void usb_tunnel_run(void)
{
    static uint8_t data[MAX_PAYLOAD + 1];
    for (int i = 0; i < CHANNELS; i++) {
        s_sock[i] = -1;
        s_use[i] = xSemaphoreCreateMutex();
    }
    s_tx = xSemaphoreCreateMutex();
    printf("OK\n");
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_log_set_vprintf(null_log);
    uart_wait_tx_done(UART_NUM_0, pdMS_TO_TICKS(100));
    uart_set_baudrate(UART_NUM_0, BAUD);
    xTaskCreate(reader_task, "tunnel_rd", 3072, NULL, 4, NULL);
    for (;;) {
        uint8_t b = 0, h[4];
        if (!rx(&b, 1) || b != 0xA5 || !rx(&b, 1) || b != 0x5A || !rx(h, 4)) continue;
        uint16_t len = h[2] | h[3] << 8;
        if (len > MAX_PAYLOAD) continue;
        if (!rx(data, len + 1)) continue;
        uint8_t sum = h[0] + h[1] + h[2] + h[3];
        for (int i = 0; i < len; i++) sum += data[i];
        if (sum == data[len]) on_frame(h[0], h[1], data, len);
    }
}
#endif
