// CSI を発生させるためのトラフィック生成
//
// 仕様 v0.5.1 §7.1 CSI-01:
//   「既知 BSSID の対象パケットを元に CSI 取得。ルーターへの送信・応答からの
//     CSI 利用方式を G0 で実測」
//
// 方式:
//   - 既定ゲートウェイへ UDP を送る（ポート 9 = discard）。
//   - ルーターが ICMP port unreachable を返せば、そのフレームを CSI として観測できる。
//   - UDP 応答が返らないルーターでも、ビーコン等の受信フレームから CSI は取れる。
//     そのため応答の有無は CSI レートの差として現れる。この差を G0 で記録する。
//   - 要求レートと実受信レートは別々に測る（CSI-07）。

#include "g0_traffic.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

static const char *TAG = "g0.traffic";

static volatile int  s_rate = CONFIG_G0_PING_RATE;
static volatile bool s_running;
static int           s_sock = -1;
static struct sockaddr_in s_dst;
static char          s_dst_str[16];

int  traffic_get_rate(void)     { return s_rate; }
void traffic_set_rate(int rate) { if (rate >= 1 && rate <= 200) { s_rate = rate; } }

static void traffic_task(void *arg)
{
    (void)arg;
    uint64_t sent = 0;
    uint8_t  payload[32] = {0};

    int64_t next = esp_timer_get_time();

    for (;;) {
        if (!s_running) {
            vTaskDelay(pdMS_TO_TICKS(100));
            next = esp_timer_get_time();
            continue;
        }

        const int rate = s_rate;
        const int64_t period_us = 1000000 / (rate > 0 ? rate : 1);

        sendto(s_sock, payload, sizeof(payload), 0,
               (struct sockaddr *)&s_dst, sizeof(s_dst));
        sent++;

        next += period_us;
        const int64_t wait_us = next - esp_timer_get_time();
        if (wait_us > 0) {
            const uint32_t tick_us = 1000000 / configTICK_RATE_HZ;
            const uint32_t ticks = (uint32_t)(wait_us / (tick_us ? tick_us : 1));
            if (ticks > 0) {
                vTaskDelay(ticks);
            }
        } else {
            // 追いつけない場合は周期を取り直す（送信を溜めない）
            next = esp_timer_get_time();
        }

        if ((sent % 6000) == 0) {
            ESP_LOGD(TAG, "sent=%llu rate=%d", (unsigned long long)sent, rate);
        }
    }
}

esp_err_t traffic_start(void)
{
    if (s_running) {
        return ESP_OK;
    }

    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif == NULL) {
        ESP_LOGE(TAG, "STA netif not found");
        return ESP_ERR_INVALID_STATE;
    }

    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(netif, &ip) != ESP_OK || ip.ip.addr == 0) {
        ESP_LOGE(TAG, "no IPv4 address yet");
        return ESP_ERR_INVALID_STATE;
    }

    memset(&s_dst, 0, sizeof(s_dst));
    s_dst.sin_family      = AF_INET;
    s_dst.sin_port        = htons(9);
    s_dst.sin_addr.s_addr = ip.gw.addr;      // 既定ゲートウェイ

    snprintf(s_dst_str, sizeof(s_dst_str), "%u.%u.%u.%u",
             (unsigned)(ip.gw.addr & 0xff),
             (unsigned)((ip.gw.addr >> 8) & 0xff),
             (unsigned)((ip.gw.addr >> 16) & 0xff),
             (unsigned)((ip.gw.addr >> 24) & 0xff));

    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_sock < 0) {
        ESP_LOGE(TAG, "socket() failed");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "target %s:9 at %d/s", s_dst_str, s_rate);

    s_running = true;
    if (xTaskCreate(traffic_task, "g0_traffic", 3072, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "task create failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
