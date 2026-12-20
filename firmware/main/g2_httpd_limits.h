#pragma once

#include "sdkconfig.h"

// ESP-IDF 5.4.1 の既定 512 バイトでは、スマホのヘッダーと管理 Cookie が収まらない。
#if CONFIG_HTTPD_MAX_REQ_HDR_LEN < 2048
#undef CONFIG_HTTPD_MAX_REQ_HDR_LEN
#define CONFIG_HTTPD_MAX_REQ_HDR_LEN 2048
#endif

// HTTPD のデバッグ出力にはヘッダーと破棄した本文が含まれる。
#define LOG_LOCAL_LEVEL ESP_LOG_WARN
