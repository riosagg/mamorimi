// CSI 取得と 1 秒集計（仕様 v0.5.1 §7.1 / §15.1）
//
// 方針:
//  - コールバック内では「短いコピーとキュー投入」だけを行う（CSI-04 相当）。
//  - コピーするのはメタデータのみ。CSI 本体はコピーしない（G0 のレート測定が目的）。
//  - キューあふれ件数を数え、あふれた場合もレート集計は継続する。
//  - 1 秒ごとにスナップショットしてコンシューマへ渡す。
//
// 実装メモ:
//  - CSI コールバックは Wi-Fi タスクのコンテキストで呼ばれる（ISR ではない）。
//    そのため FromISR 版ではなく通常版のキュー API を使う。
//  - CSI バッファはドライバが再利用する。G0 はメタデータのみ扱うので影響しない。

#include "g0.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "g0.csi";

static QueueHandle_t s_queue;
static portMUX_TYPE  s_lock = portMUX_INITIALIZER_UNLOCKED;

static struct {
    uint32_t total;
    uint32_t valid;
    uint32_t invalid;
    uint32_t other_ap;
    uint32_t drop;
    uint64_t len_sum;
    int64_t  rssi_sum;
    int64_t  last_rx_us;
    int64_t  max_gap_us;
} s_raw;

static volatile bool s_enabled;
static bool          s_started;
static uint32_t      s_window;
static uint64_t      s_total_all;   // 起動からの累積コールバック数
static uint8_t       s_bssid[6];    // 対象 AP の BSSID（CSI-02）
static bool          s_bssid_valid;
static uint32_t      s_bssid_generation; // 更新・切断と処理中のサンプルの競合を検出

static void csi_rx_cb(void *ctx, wifi_csi_info_t *info)
{
    (void)ctx;
    if (!s_enabled || info == NULL) {
        return;
    }

    const int64_t now = esp_timer_get_time();

    portENTER_CRITICAL(&s_lock);
    const bool from_target = s_bssid_valid && memcmp(info->mac, s_bssid, sizeof(s_bssid)) == 0;
    const uint32_t generation = s_bssid_generation;
    if (!from_target) {
        s_raw.total++;
        s_total_all++;
        if (s_bssid_valid) {
            s_raw.other_ap++;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    if (!from_target) {
        return;
    }

    g0_csi_meta_t meta = {0};
    meta.t_us               = now;
    meta.rssi               = info->rx_ctrl.rssi;
    meta.noise_floor        = info->rx_ctrl.noise_floor;
    meta.len                = (uint16_t)info->len;
    meta.channel            = info->rx_ctrl.channel;
    meta.secondary_channel  = info->rx_ctrl.secondary_channel;
    meta.sig_mode           = info->rx_ctrl.sig_mode;
    meta.cwb                = info->rx_ctrl.cwb;
    meta.mcs                = info->rx_ctrl.mcs;
    meta.first_word_invalid = info->first_word_invalid;

    const bool queued = xQueueSend(s_queue, &meta, 0) == pdTRUE;

    portENTER_CRITICAL(&s_lock);
    s_raw.total++;
    s_total_all++;
    // キュー操作の間に同じ AP へ再接続しても、前の接続のサンプルは集計しない。
    if (generation != s_bssid_generation) {
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    if (!queued) {
        s_raw.drop++;
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    if (meta.first_word_invalid) {
        s_raw.invalid++;
    } else {
        s_raw.valid++;
        s_raw.len_sum  += meta.len;
        s_raw.rssi_sum += meta.rssi;
    }
    if (s_raw.last_rx_us != 0) {
        const int64_t gap = now - s_raw.last_rx_us;
        if (gap > s_raw.max_gap_us) {
            s_raw.max_gap_us = gap;
        }
    }
    s_raw.last_rx_us = now;
    portEXIT_CRITICAL(&s_lock);
}

static void drain_task(void *arg)
{
    (void)arg;
    g0_csi_meta_t m;
    for (;;) {
        if (xQueueReceive(s_queue, &m, portMAX_DELAY) == pdTRUE) {
            // G0 では保存しない。キュー長とあふれの実測が目的。
        }
    }
}

void csi_probe_consume(g0_csi_second_t *out)
{
    if (out == NULL) {
        return;
    }

    portENTER_CRITICAL(&s_lock);
    const uint32_t total    = s_raw.total;
    const uint32_t valid    = s_raw.valid;
    const uint32_t invalid  = s_raw.invalid;
    const uint32_t other_ap = s_raw.other_ap;
    const uint32_t drop     = s_raw.drop;
    const uint64_t len_sum  = s_raw.len_sum;
    const int64_t  rssi_sum = s_raw.rssi_sum;
    const int64_t  last_rx  = s_raw.last_rx_us;
    const int64_t  max_gap  = s_raw.max_gap_us;

    memset(&s_raw, 0, sizeof(s_raw));
    // 秒をまたぐ受信間隔も測れるよう、最終受信時刻だけは引き継ぐ。
    s_raw.last_rx_us = last_rx;
    portEXIT_CRITICAL(&s_lock);

    out->window_index = s_window++;
    out->total        = total;
    out->valid        = valid;
    out->invalid      = invalid;
    out->other_ap     = other_ap;
    out->queue_drop   = drop;
    out->len_sum      = (uint32_t)len_sum;
    out->rssi_sum     = (int32_t)rssi_sum;
    out->max_gap_ms   = (uint32_t)(max_gap / 1000);
    out->last_rx_us   = last_rx;
}

void csi_probe_set_bssid(const uint8_t bssid[6])
{
    portENTER_CRITICAL(&s_lock);
    s_bssid_valid = bssid != NULL;
    if (s_bssid_valid) {
        memcpy(s_bssid, bssid, sizeof(s_bssid));
    }
    s_bssid_generation++;
    portEXIT_CRITICAL(&s_lock);
}

uint64_t csi_probe_total_callbacks(void)
{
    portENTER_CRITICAL(&s_lock);
    const uint64_t t = s_total_all;
    portEXIT_CRITICAL(&s_lock);
    return t;
}

bool csi_probe_running(void)
{
    return s_enabled;
}

esp_err_t csi_probe_set_enabled(bool en)
{
    s_enabled = en;
    return esp_wifi_set_csi(en);
}

esp_err_t csi_probe_start(void)
{
    if (s_started) {
        return ESP_OK;
    }

    s_queue = xQueueCreate(CONFIG_G0_CSI_QUEUE_LEN, sizeof(g0_csi_meta_t));
    if (s_queue == NULL) {
        ESP_LOGE(TAG, "queue alloc failed");
        return ESP_ERR_NO_MEM;
    }

    // 受信フレームは管理フレームとデータフレームに限定する。
    // 他 AP のパケットの混入は MAC レベルで完全には排除できないため、
    // G0 では「混入し得る」前提でレートを測る（CSI-02 / §7.3）。
    wifi_promiscuous_filter_t filter = {
        .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA,
    };
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous_filter(&filter), TAG, "filter");
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous(true), TAG, "promiscuous");

    wifi_csi_config_t csi_cfg = {0};
    csi_cfg.lltf_en           = true;
    csi_cfg.htltf_en          = true;
    csi_cfg.stbc_htltf2_en    = true;
    csi_cfg.ltf_merge_en      = true;
    // 隣接サブキャリアの平滑化は、動き検知では生の値が欲しいので無効にする。
    csi_cfg.channel_filter_en = false;
    csi_cfg.manu_scale        = false;
    // ACK フレームも CSI として取得する。これが無いと、自分が送った UDP に対する
    // ルーターの ACK を取りこぼし、実効レートが大きく下がる（G0 の実測対象）。
    csi_cfg.dump_ack_en       = true;

    ESP_RETURN_ON_ERROR(esp_wifi_set_csi_config(&csi_cfg), TAG, "csi_config");
    ESP_RETURN_ON_ERROR(esp_wifi_set_csi_rx_cb(csi_rx_cb, NULL), TAG, "csi_cb");

    if (xTaskCreate(drain_task, "g0_csi_drain", 3072, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "drain task create failed");
        return ESP_ERR_NO_MEM;
    }

    s_enabled = true;
    ESP_RETURN_ON_ERROR(esp_wifi_set_csi(true), TAG, "csi_on");

    s_started = true;
    ESP_LOGI(TAG, "CSI started (queue=%d)", CONFIG_G0_CSI_QUEUE_LEN);
    return ESP_OK;
}
