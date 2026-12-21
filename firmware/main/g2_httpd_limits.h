#pragma once

#include "sdkconfig.h"

// スマホのヘッダーと管理 Cookie 用に、ESP-IDF 5.5.7 の既定 1024 バイトから拡張する。
#if CONFIG_HTTPD_MAX_REQ_HDR_LEN < 2048
#undef CONFIG_HTTPD_MAX_REQ_HDR_LEN
#define CONFIG_HTTPD_MAX_REQ_HDR_LEN 2048
#endif

// HTTPD のデバッグ出力にはヘッダーと破棄した本文が含まれる。
#define LOG_LOCAL_LEVEL ESP_LOG_WARN
