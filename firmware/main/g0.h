// G0 計測用ファームウェア 共通定義
// 仕様: Wi-Fi見守りセンサー MVP仕様書 v0.5.1 §7.1, §15.1
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_hmac.h"
#include "esp_wifi_types.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---- CSI 1 サンプルのメタデータ（バッファ本体はコピーしない）----
typedef struct {
    uint32_t seq;               // 受信順
    int64_t  t_us;              // esp_timer の受信時刻
    int8_t   rssi;
    int8_t   noise_floor;
    uint16_t len;               // CSI 長（bytes）
    uint8_t  channel;           // 受信チャンネル
    uint8_t  secondary_channel;
    uint8_t  sig_mode;          // 0=non-HT, 1=HT
    uint8_t  cwb;               // 0=20MHz, 1=40MHz
    uint8_t  mcs;
    bool     first_word_invalid;
} g0_csi_meta_t;

// ---- 1 秒集計 ----
typedef struct {
    uint32_t window_index;      // 起動からの秒
    uint32_t total;             // 受信した CSI の総数
    uint32_t valid;             // 接続先 AP の有効サンプル（first_word_invalid=false）
    uint32_t invalid;           // 無効
    uint32_t other_ap;          // 接続先が確定しているときの、別の送信元の件数
    uint32_t queue_drop;        // キューあふれ
    uint32_t len_sum;           // 平均計算用
    int32_t  rssi_sum;          // 平均計算用
    uint32_t max_gap_ms;        // 直前受信からの最大間隔
    int64_t  last_rx_us;        // 最終受信時刻
} g0_csi_second_t;

// ---- csi_probe ----
esp_err_t csi_probe_start(void);
void      csi_probe_set_bssid(const uint8_t bssid[6]);   // 接続先 AP を設定。NULL で無効化
void      csi_probe_consume(g0_csi_second_t *out);   // 直近の確定 1 秒を取得
uint64_t  csi_probe_total_callbacks(void);
bool      csi_probe_running(void);
esp_err_t csi_probe_set_enabled(bool en);

// ---- boot_probe（GPIO9 = BOOT）----
typedef enum {
    G0_BOOT_NONE = 0,
    G0_BOOT_SHORT,              // 1s 未満
    G0_BOOT_AP_WINDOW,          // 5s 以上 15s 未満
    G0_BOOT_FACTORY_STAGE1,     // 15s 以上
} g0_boot_class_t;

esp_err_t boot_probe_start(void);
uint32_t  boot_probe_press_count(void);
uint32_t  boot_probe_max_press_ms(void);
uint32_t  boot_probe_boot_time_pressed_ms(void);   // 電源投入時に押されていた時間
uint32_t  boot_probe_setup_requests(void);

// ---- g0_report ----
esp_err_t report_start(void);
void      report_set_enabled(bool en);
bool      report_enabled(void);

// ---- g0_console ----
// 起動時の初回設定と、コンソールからの設定変更で使う。
void g0_console_read_wifi_config(wifi_config_t *config);
void g0_console_task(void *arg);

// ---- Wi-Fi 設定の暗号化保存 ----
esp_err_t g0_wifi_store_init(void);
bool g0_wifi_store_ready(void);
hmac_key_id_t g0_wifi_store_key_slot(void);
esp_err_t g0_wifi_store_load(wifi_config_t *config);
esp_err_t g0_wifi_store_save(const wifi_config_t *config);
bool g0_wifi_password_valid(const uint8_t *password, size_t length);

// ---- TLS 1 回計測 ----
void g0_tls_probe_once(void);

// ---- ヒープ・TLS 計測 ----
typedef struct {
    uint32_t free_min;          // 計測中の最小 free heap
    uint32_t largest_min;       // 計測中の最小 largest block
    uint32_t samples;
} g0_heap_min_t;

void      heap_min_reset(void);
void      heap_min_start(uint32_t period_ms);
void      heap_min_stop(g0_heap_min_t *out);
bool      heap_min_running(void);

#ifdef __cplusplus
}
#endif
