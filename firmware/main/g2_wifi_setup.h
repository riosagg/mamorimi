#pragma once

#include "esp_err.h"
#include "esp_netif.h"

// Wi-Fi 初期化後、STA を起動する前に呼ぶ。成功時は暗号化領域から設定を読み直す。
esp_err_t g2_wifi_setup_run(esp_netif_t *sta_netif);
