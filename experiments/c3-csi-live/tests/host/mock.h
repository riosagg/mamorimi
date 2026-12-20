#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

typedef int esp_err_t;
#define ESP_ERR_NOT_FOUND 5
#define ESP_ERR_NVS_NOT_FOUND 7
typedef int nvs_handle_t;
#define ESP_OK 0
#define ESP_FAIL 1
#define ESP_ERR_INVALID_STATE 2
#define ESP_ERR_INVALID_ARG 3
#define ESP_ERR_NO_MEM 4
#define ESP_ERR_HTTP_EAGAIN 6
typedef enum { ESP_LOG_ERROR = 1, ESP_LOG_INFO = 3 } esp_log_level_t;
esp_log_level_t esp_log_level_get(const char *tag);
void esp_log_level_set(const char *tag, esp_log_level_t level);
#define ESP_LOGI(tag, ...) ((void)(tag))
#define ESP_LOGW(tag, ...) ((void)(tag))
#define ESP_LOGE(tag, ...) ((void)(tag))
typedef int SemaphoreHandle_t;
typedef int TickType_t;
#define portMAX_DELAY 9999
#define pdMS_TO_TICKS(t) (t)
#define tskIDLE_PRIORITY 0
#define pdPASS 1
typedef struct {
    const char *server;
    bool start;
    void (*sync_cb)(struct timeval *);
} esp_sntp_config_t;
#define ESP_NETIF_SNTP_DEFAULT_CONFIG(name) {.server = (name), .start = true}
#define HTTP_EVENT_ON_DATA 1
#define HTTP_EVENT_HEADERS_SENT 2
#define HTTP_EVENT_ON_HEADER 3
#define HTTP_TRANSPORT_OVER_SSL 2
#define HTTP_METHOD_POST 3

typedef struct {
    int event_id;
    void *user_data;
    char *data;
    int data_len;
    void *client;
} esp_http_client_event_t;

typedef struct {
    const char *host, *path;
    int transport_type;
    int (*crt_bundle_attach)(void *);
    int timeout_ms, method;
    bool disable_auto_redirect;
    int buffer_size, buffer_size_tx;
    int (*event_handler)(esp_http_client_event_t *);
    void *user_data;
} esp_http_client_config_t;

typedef esp_http_client_config_t *esp_http_client_handle_t;
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *);
int esp_http_client_set_header(esp_http_client_handle_t, const char *, const char *);
int esp_http_client_set_post_field(esp_http_client_handle_t, const char *, size_t);
int esp_http_client_perform(esp_http_client_handle_t);
int esp_http_client_open(esp_http_client_handle_t, int);
int esp_http_client_write(esp_http_client_handle_t, const char *, int);
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t);
int esp_http_client_read(esp_http_client_handle_t, char *, int);
int esp_http_client_set_timeout_ms(esp_http_client_handle_t, int);
int esp_http_client_get_status_code(esp_http_client_handle_t);
int esp_http_client_cleanup(esp_http_client_handle_t);
int esp_http_client_set_url(esp_http_client_handle_t, const char *);
int esp_http_client_set_user_data(esp_http_client_handle_t, void *);
int esp_http_client_close(esp_http_client_handle_t);
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t);
int esp_crt_bundle_attach(void *);
SemaphoreHandle_t xSemaphoreCreateMutex(void);
void xSemaphoreTake(SemaphoreHandle_t, int);
void xSemaphoreGive(SemaphoreHandle_t);
int xTaskCreate(void (*)(void *), const char *, unsigned, void *, int, void *);
void vTaskDelete(void *);
void esp_fill_random(void *, size_t);
int64_t esp_timer_get_time(void);
int nvs_get_blob(nvs_handle_t, const char *, void *, size_t *);
int nvs_set_blob(nvs_handle_t, const char *, const void *, size_t);
int nvs_commit(nvs_handle_t);
int esp_netif_sntp_init(esp_sntp_config_t *);
int esp_netif_sntp_start(void);
int esp_netif_sntp_sync_wait(int);
static inline void mbedtls_platform_zeroize(void *dst, size_t len) { memset(dst, 0, len); }

int mbedtls_sha256(const unsigned char *,size_t,unsigned char *,int);
size_t strlcat(char *,const char *,size_t);

typedef uint8_t StackType_t;
static inline unsigned uxTaskGetStackHighWaterMark(void *task) { (void)task; return 4096; }
