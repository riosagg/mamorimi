// トラフィック生成の公開インターフェース
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t traffic_start(void);
int       traffic_get_rate(void);
void      traffic_set_rate(int rate);

#ifdef __cplusplus
}
#endif
