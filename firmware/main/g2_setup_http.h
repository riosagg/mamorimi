#pragma once

#include <stdatomic.h>

#include "esp_http_server.h"
#include "esp_timer.h"
#include "esp_wifi_types.h"

#define G2_SETUP_HOST "192.168.4.1"
#define G2_SETUP_ORIGIN "http://" G2_SETUP_HOST
#define G2_ADMIN_CODE_LEN 16
#define G2_TOKEN_LEN 32
#define G2_AP_IDLE_S (15U * 60)
#define G2_AP_MAX_S (30U * 60)

typedef enum {
    G2_SETUP_READY,
    G2_SETUP_CONNECT_FAILED,
    G2_SETUP_SAVE_FAILED,
    G2_SETUP_SAVED,
} g2_setup_result_t;

typedef struct {
    uint32_t opened_at;
    atomic_uint last_action;
    char admin_code[G2_ADMIN_CODE_LEN];
    char session_id[G2_TOKEN_LEN + 1];
    char csrf[G2_TOKEN_LEN + 1];
    uint32_t session_started_at;
    uint32_t auth_retry_at;
    unsigned failed_logins;
    // HTTP タスクから接続試験へ渡し、サーバーを停止してから読み取る。
    atomic_bool submitted;
    wifi_config_t candidate;
    g2_setup_result_t result;
} g2_setup_t;

static inline uint32_t g2_setup_now(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000);
}

static inline uint32_t g2_setup_remaining(const g2_setup_t *setup, uint32_t now)
{
    const uint32_t opened = now - setup->opened_at;
    const uint32_t last_action = atomic_load(&setup->last_action);
    const uint32_t idle = now >= last_action ? now - last_action : 0;
    if (opened >= G2_AP_MAX_S || idle >= G2_AP_IDLE_S) {
        return 0;
    }
    const uint32_t until_max = G2_AP_MAX_S - opened;
    const uint32_t until_idle = G2_AP_IDLE_S - idle;
    return until_max < until_idle ? until_max : until_idle;
}

esp_err_t g2_setup_http_start(httpd_handle_t *server, g2_setup_t *setup);
