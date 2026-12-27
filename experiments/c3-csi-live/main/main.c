#include "measurement.h"
#include "calibration.h"
#include "debug_log.h"
#include "device_identity.h"
#include "local_discovery.h"
#include "wifi_settings.h"
#include "setup_network.h"
#include "setup_network_state.h"
#include "login_limits.h"
#include "local_update.h"

#include <stdbool.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dashboard_access.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_ap_get_sta_list.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "notification_monitor.h"
#include "recovery.h"
#include "nvs.h"
#include "measurement_probe.h"
#include "sdkconfig.h"
#include "dev_csi.h"
#if CONFIG_CSI_LIVE_DEV_METRICS
#include "dev_metrics.h"
#endif
#include "telegram_display.h"
#include "telegram_settings.h"
#include "telegram_remote.h"
#include "threshold_settings.h"
#include "user_storage.h"

static struct {
    uint32_t epoch, sent, replies;
    bool active;
} probe_status; // Protected by lock, no socket access from the capture task.

enum {
    // On a single-core C3, synchronous TLS and password verification can
    // otherwise starve both the 100 ms probe timer's task and CSI capture.
    DASHBOARD_PRIORITY = tskIDLE_PRIORITY + 2,
    CAPTURE_PRIORITY = DASHBOARD_PRIORITY + 1,
    PROBE_PRIORITY = CAPTURE_PRIORITY + 1,
};

typedef struct {
    uint32_t epoch;
    uint32_t peer_ip;
    uint32_t ip;
    uint8_t peer_mac[6];
    bool dns_eligible;
} connection_t;

static const char *TAG = "csi_live";
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static connection_t connection;
static measurement_snapshot_t latest_measurement;
static portMUX_TYPE debug_lock = portMUX_INITIALIZER_UNLOCKED;
static debug_log_t *debug_log;
static SemaphoreHandle_t calibration_mutex;
static calibration_t calibration;
static QueueHandle_t frames;
static uint8_t interface_mac[6];
static nvs_handle_t settings;
static user_storage_status_t storage_status;
static bool storage_check_requested;
static bool setup_mode;
static bool network_configured, console_enabled;
static wifi_config_t saved_wifi, direct_wifi;
static wifi_direct_mode_t direct_mode;
static wifi_retry_t wifi_retry;
static RTC_NOINIT_ATTR uint32_t requested_mode;
static const uint32_t boot_setup = 0x7af41365;
static const uint32_t boot_view = 0x8ac68f25;
static const uint32_t boot_wait = 0x6f3b28a1;
static login_limits_t login_limits;
// Latest successful password verification, kept as milliseconds only so the
// USB console can report the measured cost without exposing the password.
static int64_t login_verification_us, login_request_us, login_verified_at;
static bool viewer_data_reported;
static bool page_reported;
#if CONFIG_IDF_TARGET_ESP32S3
static const gpio_num_t boot_gpio = GPIO_NUM_0;
#else
static const gpio_num_t boot_gpio = GPIO_NUM_9;
#endif

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char setup_index_start[] asm("_binary_setup_index_gz_start");
extern const char setup_index_end[] asm("_binary_setup_index_gz_end");
extern const char locale_en_start[] asm("_binary_locale_en_gz_start");
extern const char locale_en_end[] asm("_binary_locale_en_gz_end");
extern const char locale_zh_hans_start[] asm("_binary_locale_zh_hans_gz_start");
extern const char locale_zh_hans_end[] asm("_binary_locale_zh_hans_gz_end");
extern const char locale_es_start[] asm("_binary_locale_es_gz_start");
extern const char locale_es_end[] asm("_binary_locale_es_gz_end");

static bool read_cookies(httpd_req_t *req, char cookies[192])
{
    return httpd_req_get_hdr_value_str(req, "Cookie", cookies, 192) == ESP_OK;
}

static bool viewer(httpd_req_t *req)
{
    char cookies[192];
    return !setup_mode && read_cookies(req, cookies) && dashboard_session_matches(cookies);
}

static esp_err_t deny(httpd_req_t *req)
{
    httpd_resp_set_status(req, "403 Forbidden");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "Access denied");
}

static esp_err_t select_response_encoding(httpd_req_t *req, bool identity_available, bool gzip_available, setup_encoding_t *encoding)
{
    char small[128];
    size_t size = httpd_req_get_hdr_value_len(req, "Accept-Encoding") + 1;
    char *header = size <= sizeof(small) ? small : malloc(size);
    if (!header) return ESP_ERR_NO_MEM;
    esp_err_t err = httpd_req_get_hdr_value_str(req, "Accept-Encoding", header, size);
    if (err == ESP_OK || err == ESP_ERR_NOT_FOUND) {
        *encoding = setup_select_encoding(err == ESP_OK ? header : NULL, identity_available, gzip_available);
        err = httpd_resp_set_hdr(req, "Vary", "Accept-Encoding");
    }
    if (header != small) free(header);
    return err;
}

static esp_err_t encoding_unavailable(httpd_req_t *req)
{
    httpd_resp_set_status(req, "406 Not Acceptable");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t index_handler(httpd_req_t *req)
{
    char csrf[33]={0},cookie_header[128]={0};
    if (setup_mode && !setup_network_bootstrap(req,csrf,cookie_header)) return deny(req);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                       "img-src data:; connect-src 'self'; frame-ancestors 'none'; form-action 'none'; base-uri 'none'");
    int64_t started = esp_timer_get_time();
    esp_err_t response;
    setup_encoding_t encoding;
    response = select_response_encoding(req, true, setup_mode, &encoding);
    if (response != ESP_OK) return response;
    if (encoding == SETUP_ENCODING_UNAVAILABLE) return encoding_unavailable(req);
    if (setup_mode) {
        // Keep the AP response small. The page obtains its session from /api/session.
        if (encoding == SETUP_ENCODING_GZIP) {
            httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
            response = httpd_resp_send(req, setup_index_start, setup_index_end - setup_index_start);
        } else {
            response = httpd_resp_sendstr(req, index_html_start);
        }
    } else {
        // The dashboard can choose its initial view without a separate session request.
        static const char prefix[] = "<!doctype html>\n<html lang=\"ja\">\n";
        if (strncmp(index_html_start, prefix, sizeof(prefix) - 1) == 0) {
            const char *mode = !dashboard_password_set() ? "unconfigured" : viewer(req) ? "viewer" : "login";
            char intro[366];
            snprintf(intro, sizeof(intro), "%s<meta name=\"mimamori-entry\" content=\"%s\"><meta name=\"mimamori-network\" content=\"%s\"><meta name=\"mimamori-csrf\" content=\"\"><meta name=\"mimamori-direct\" content=\"%s\">\n",
                     prefix, mode, network_configured || direct_mode != WIFI_DIRECT_OFF ? "ready" : "missing",
                     direct_mode != WIFI_DIRECT_OFF ? "direct" : "");
            response = httpd_resp_send_chunk(req, intro, HTTPD_RESP_USE_STRLEN);
            if (response == ESP_OK) {
                response = httpd_resp_send_chunk(req, index_html_start + sizeof(prefix) - 1, HTTPD_RESP_USE_STRLEN);
            }
            if (response == ESP_OK) {
                response = httpd_resp_send_chunk(req, NULL, 0);
            }
        } else {
            response = httpd_resp_sendstr(req, index_html_start);
        }
    }
    if (response == ESP_OK && !page_reported) {
        page_reported = true;
        ESP_LOGI(TAG, "%s page served in %u ms", setup_mode ? "Setup" : "Dashboard",
                 (unsigned)((esp_timer_get_time() - started) / 1000));
    }
    return response;
}

static esp_err_t locale_handler(httpd_req_t *req)
{
    static const struct {
        const char *query, *start, *end;
    } catalogs[] = {
        {"lang=en", locale_en_start, locale_en_end},
        {"lang=zh-Hans", locale_zh_hans_start, locale_zh_hans_end},
        {"lang=es", locale_es_start, locale_es_end},
    };
    char query[16];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        for (unsigned i = 0; i < sizeof(catalogs) / sizeof(catalogs[0]); ++i) {
            if (strcmp(query, catalogs[i].query)) continue;
            setup_encoding_t encoding;
            esp_err_t err = select_response_encoding(req, false, true, &encoding);
            if (err != ESP_OK) return err;
            if (encoding == SETUP_ENCODING_UNAVAILABLE) return encoding_unavailable(req);
            httpd_resp_set_type(req, "application/json; charset=utf-8");
            httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
            httpd_resp_set_hdr(req, "Cache-Control", "no-store");
            return httpd_resp_send(req, catalogs[i].start, catalogs[i].end - catalogs[i].start);
        }
    }
    return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Language not available");
}

static const char *score_text(int value, char buffer[16])
{
    if (value < 0) {
        return "null";
    }
    snprintf(buffer, 16, "%d", value);
    return buffer;
}

static uint32_t request_ipv4(httpd_req_t *req);

static void select_direct_peer(uint32_t ip)
{
    if (!ip) return;
    portENTER_CRITICAL(&lock);
    uint32_t epoch = connection.epoch;
    bool has_peer = connection.peer_ip != 0;
    portEXIT_CRITICAL(&lock);
    if (has_peer) return;

    // Match the authenticated browser to its Wi-Fi client. The optional
    // sensor uses its own address, without becoming this device's CSI peer.
    wifi_sta_list_t stations;
    wifi_sta_mac_ip_list_t leases;
    if (esp_wifi_ap_get_sta_list(&stations) != ESP_OK ||
        esp_wifi_ap_get_sta_list_with_ip(&stations, &leases) != ESP_OK) return;
    for (int i = 0; i < leases.num; ++i) {
        if (leases.sta[i].ip.addr != ip) continue;
        portENTER_CRITICAL(&lock);
        if (connection.epoch == epoch && !connection.peer_ip) {
            connection.peer_ip = ip;
            memcpy(connection.peer_mac, leases.sta[i].mac, sizeof(connection.peer_mac));
            ++connection.epoch;
        }
        portEXIT_CRITICAL(&lock);
        return;
    }
}

// Caller holds lock. A probe from a previous lease never belongs to this link.
static measurement_link_t measurement_link_locked(void)
{
    measurement_link_t link = {
        .epoch = connection.epoch, .has_ip = connection.ip != 0,
        .direct = direct_mode != WIFI_DIRECT_OFF,
        .connected = connection.peer_ip != 0, .dns_eligible = connection.dns_eligible,
    };
    if (link.connected && probe_status.epoch == link.epoch) {
        link.dns_active = probe_status.active;
        link.dns_sent = probe_status.sent;
        link.dns_replies = probe_status.replies;
    }
    return link;
}

// Copy the link and the completed measurement together. The dashboard,
// Telegram and USB share one set of validity, readiness and freshness rules.
static thresholds_t read_measurement(measurement_snapshot_t *sample)
{
    portENTER_CRITICAL(&lock);
    measurement_link_t link = measurement_link_locked();
    *sample = latest_measurement;
    portEXIT_CRITICAL(&lock);
    measurement_validate(sample, link, esp_timer_get_time());
    thresholds_t limits;
    if (threshold_settings_get(&limits) != sample->threshold_revision)
        sample->signals = (detection_signals_t){0};
    return limits;
}

bool telegram_device_status(telegram_language_t language, char *body, size_t size)
{
    measurement_snapshot_t current;
    thresholds_t limits = read_measurement(&current);
    detection_t result = current.detection;
    telegram_measurement_t value = {
        .ready = current.ready,
        .walk = result.walk, .motion = result.motion,
        .breath = result.recent_walk >= 0 ? result.breath : SCORE_UNKNOWN,
        .walk_limit = limits.walk, .motion_limit = limits.motion, .breath_limit = limits.breath,
        .signals = current.signals,
    };
    return telegram_measurement_text(language, &value, body, size);
}

static const char *signal_text(notification_signal_t signal)
{
    if (signal == SIGNAL_UNKNOWN) return "null";
    return signal == SIGNAL_DETECTED ? "true" : "false";
}

static debug_status_t debug_status(void)
{
    portENTER_CRITICAL(&debug_lock);
    debug_status_t status = debug_log_status(debug_log);
    portEXIT_CRITICAL(&debug_lock);
    return status;
}

uint64_t device_debug_grant(uint32_t revision)
{
    portENTER_CRITICAL(&debug_lock);
    uint64_t grant = debug_log_grant(debug_log, revision);
    portEXIT_CRITICAL(&debug_lock);
    return grant;
}

bool device_debug_snapshot(debug_export_t *view, const debug_telegram_request_t *request)
{
    portENTER_CRITICAL(&debug_lock);
    bool ok = debug_log_allowed(debug_log, request) && debug_log_snapshot(debug_log, view);
    portEXIT_CRITICAL(&debug_lock);
    return ok;
}

bool device_debug_read(const debug_export_t *view, int64_t minute, debug_minute_t *row,
                       const debug_telegram_request_t *request)
{
    portENTER_CRITICAL(&debug_lock);
    bool ok = debug_log_allowed(debug_log, request) && debug_log_read(debug_log, view, minute, row);
    portEXIT_CRITICAL(&debug_lock);
    return ok;
}

static uint32_t log_recipient(void)
{
    return direct_mode == WIFI_DIRECT_OFF && telegram_clock_ready() ? telegram_private_revision(NULL) : 0;
}

static void record_debug_sample(const measurement_snapshot_t *sample, thresholds_t limits, idle_diagnostics_t idle)
{
    uint32_t session = debug_status().session;
    if (!session) return;
    uint32_t heap = esp_get_free_heap_size();
    portENTER_CRITICAL(&debug_lock);
    if (session == debug_log_status(debug_log).session)
        debug_log_record(debug_log, sample, limits, heap, idle);
    portEXIT_CRITICAL(&debug_lock);
}

// Append to the authenticated status response. Polling only observes the job.
static bool append_calibration(char *out, size_t size)
{
    static const char *const phases[] = {
        "idle", "exit", "warmup", "quiet", "confirm", "wait", "prepMove", "move",
        "prepCross", "cross", "rest", "result", "failed"
    };
    static const char *const reasons[] = {"", "link", "changed", "timeout", "quality", "noisy"};
    _Static_assert(sizeof(phases) / sizeof(*phases) == CAL_FAILED + 1, "Missing calibration phase");
    xSemaphoreTake(calibration_mutex, portMAX_DELAY);
    calibration_status_t s = calibration.status;
    unsigned elapsed = s.id ? (unsigned)(calibration.last - calibration.started) : 0;
    xSemaphoreGive(calibration_mutex);
    const char *peer = direct_mode == WIFI_DIRECT_HOST ? "phone" :
                       direct_mode == WIFI_DIRECT_SENSOR ? "sensor" : "router";
    if (s.phase != CAL_RESULT) s.detected = 0;
    int n = snprintf(out, size,
        ",\"calibration\":{\"id\":%" PRIu32 ",\"phase\":\"%s\",\"reason\":\"%s\",\"peer\":\"%s\","
        "\"remaining\":%u,\"elapsed\":%u,\"streak\":%u,\"valid\":%u,\"missing\":%u,"
        "\"moveParts\":%u,\"crossParts\":%u,\"rest\":%s,\"restValid\":%u,\"restHits\":%u,"
        "\"eligible\":%u,\"detected\":%u,\"walk\":%u,\"motion\":%u,\"breath\":%u}}",
        s.id, phases[s.phase], reasons[s.reason], peer, s.remaining, elapsed, s.streak,
        s.valid, s.missing, s.move_parts, s.cross_parts, s.rest ? "true" : "false",
        s.rest_valid, s.rest_hits, s.eligible, s.detected,
        s.detected & DETECT_WALK ? s.candidate.walk : 0,
        s.detected & DETECT_MOTION ? s.candidate.motion : 0,
        s.detected & DETECT_BREATH ? s.candidate.breath : 0);
    return n > 0 && (size_t)n < size;
}

static esp_err_t status_handler(httpd_req_t *req)
{
    if (!viewer(req)) {
        return deny(req);
    }
    if (direct_mode == WIFI_DIRECT_HOST) select_direct_peer(request_ipv4(req));
    measurement_snapshot_t current;
    thresholds_t limits = read_measurement(&current);
    bool connected = current.link.connected;
    detection_t result = current.detection;
    detection_signals_t signals = current.signals;
    debug_status_t debug = debug_status();
    uint32_t recipient = debug.session ? log_recipient() : 0;
    char walk_text[16], breath_text[16], rate_text[16], motion_text[16];
    recovery_status_t recovery;
    power_recovery_status(&recovery);
    char body[1472], concentration_text[16];
    int length = snprintf(body, sizeof(body),
             "{\"target\":\"%s\",\"wifi\":%s,\"pps\":%u,\"heap\":%u,\"minHeap\":%u,\"walk\":%s,\"breath\":%s,"
             "\"logSession\":%" PRIu32 ",\"logMinutes\":%u,\"logPrivate\":%" PRIu32 ",\"logShared\":%s,"
             "\"breathsTenths\":%s,\"moving\":%s,\"breathing\":%s,\"breathBlocked\":%s,"
             "\"concentration\":%s,\"isolated\":%u,\"improvedDetection\":%s,"
             "\"walkLimit\":%u,\"breathLimit\":%u,\"telegramConfigured\":%s,\"travelUntil\":%lu,"
             "\"dnsEligible\":%s,\"dnsActive\":%s,\"dnsSent\":%u,\"dnsReplies\":%u,"
             "\"measurementReady\":%s,\"measurementSeconds\":%u,\"measurementRequired\":%u,"
             "\"recovery\":\"%s\",\"recoveryNotice\":\"%s\",\"stableSeconds\":%u,\"motion\":%s,\"motionDetected\":%s,\"motionLimit\":%u}",
             CONFIG_IDF_TARGET, connected ? "true" : "false", current.counts.accepted,
             (unsigned)esp_get_free_heap_size(), (unsigned)esp_get_minimum_free_heap_size(),
             score_text(result.walk, walk_text), score_text(result.breath, breath_text),
             debug.session, debug.minutes, recipient, recipient && recipient == debug.telegram_revision ? "true" : "false",
             score_text(result.breaths_tenths, rate_text), signal_text(signals.walk),
             signal_text(signals.breath), signals.breath_blocked ? "true" : "false",
             score_text(result.concentration, concentration_text), result.isolated,
             IMPROVED_DETECTION ? "true" : "false", limits.walk, limits.breath,
             telegram_configured() ? "true" : "false", (unsigned long)notification_travel_until(),
             connected && current.link.dns_eligible ? "true" : "false", current.link.dns_active ? "true" : "false",
             (unsigned)current.link.dns_sent, (unsigned)current.link.dns_replies,
             current.ready ? "true" : "false", current.stable_seconds,
             current.required_seconds ? current.required_seconds : RECOVERY_STABLE_SECONDS,
             recovery.phase, recovery.notice, recovery.stable_seconds, score_text(result.motion, motion_text),
             signal_text(signals.motion), limits.motion);
    if (length < 1 || length >= (int)sizeof(body) || !append_calibration(body + length - 1, sizeof(body) - length + 1))
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Status too long");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t response = httpd_resp_sendstr(req, body);
    if (response == ESP_OK && current.counts.accepted && !viewer_data_reported) {
        viewer_data_reported = true;
        ESP_LOGI(TAG, "Dashboard CSI served: %u packets/sec; minimum heap %u bytes", current.counts.accepted,
                 (unsigned)esp_get_minimum_free_heap_size());
    }
    return response;
}

static esp_err_t json_body(httpd_req_t *req, const char *body)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t empty_body(httpd_req_t *req)
{
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, NULL, 0);
}

static int receive_body(httpd_req_t *req, char *body, size_t capacity)
{
    if (!req->content_len || req->content_len >= capacity) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request length");
        return -1;
    }
    size_t received = 0;
    while (received < req->content_len) {
        int count = httpd_req_recv(req, body + received, req->content_len - received);
        if (count <= 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Incomplete request");
            return -1;
        }
        received += count;
    }
    body[received] = '\0';
    return received;
}

static esp_err_t session_handler(httpd_req_t *req)
{
    char body[256],csrf[33]={0},cookie_header[128]={0};
    if (setup_mode && !setup_network_bootstrap(req,csrf,cookie_header)) return deny(req);
    snprintf(body,sizeof(body),"{\"setup\":%s,\"configured\":%s,\"viewer\":%s,\"networkConfigured\":%s,\"csrf\":\"%s\"}",
        setup_mode?"true":"false",dashboard_password_set()?"true":"false",viewer(req)?"true":"false",
        (setup_mode?setup_network_registered():network_configured||direct_mode!=WIFI_DIRECT_OFF)?"true":"false",csrf);
    return json_body(req,body);
}

static bool action_header(httpd_req_t *req, const char *action)
{
    char header[12];
    return httpd_req_get_hdr_value_str(req, "X-CSI-Action", header, sizeof(header)) == ESP_OK
        && !strcmp(header, action);
}

static bool same_origin(httpd_req_t *req)
{
    char host[88],origin[100],ip[16]={0};
    if(httpd_req_get_hdr_value_str(req,"Host",host,sizeof(host))!=ESP_OK)return false;
    size_t origin_length=httpd_req_get_hdr_value_len(req,"Origin");
    if(origin_length>=sizeof(origin))return false;
    origin[0]=0;
    if(origin_length && httpd_req_get_hdr_value_str(req,"Origin",origin,sizeof(origin))!=ESP_OK)return false;
    portENTER_CRITICAL(&lock);esp_ip4_addr_t current={.addr=connection.ip};portEXIT_CRITICAL(&lock);
    if(current.addr)snprintf(ip,sizeof(ip),IPSTR,IP2STR(&current));
    return device_request_origin(host,origin,ip,setup_mode);
}

static bool viewer_action(httpd_req_t *req)
{
    return !setup_mode && same_origin(req) && action_header(req, "viewer");
}

static bool settings_writer(httpd_req_t *req)
{
    return setup_mode ? setup_network_writer(req) : viewer_action(req) && viewer(req);
}

#if CONFIG_CSI_LIVE_LOCAL_UPDATE
static esp_err_t local_update_handler(httpd_req_t *req)
{
    if (!viewer_action(req) || !viewer(req)) {
        deny(req);
        return ESP_FAIL;
    }
    return local_update_upload(req);
}
#endif

static const char expired_viewer_cookie[] =
    "mimamori_view=; Max-Age=0; Path=/; Secure; HttpOnly; SameSite=Strict";

// The peer address comes from the accepted socket, never from HTTP headers.
// All zero means the address is unavailable; such attempts share one slot.
static uint32_t request_ipv4(httpd_req_t *req)
{
    struct sockaddr_storage peer;
    socklen_t size = sizeof(peer);
    int socket = httpd_req_to_sockfd(req);
    if (socket < 0 || getpeername(socket, (struct sockaddr *)&peer, &size)) {
        return 0;
    }
    if (peer.ss_family == AF_INET) {
        return ((struct sockaddr_in *)&peer)->sin_addr.s_addr;
    }
    if (peer.ss_family == AF_INET6) {
        const uint8_t *bytes = ((struct sockaddr_in6 *)&peer)->sin6_addr.s6_addr;
        static const uint8_t mapped[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255};
        // Treat IPv4-mapped IPv6 peers as the same client as their plain IPv4 form.
        if (!memcmp(bytes, mapped, sizeof(mapped))) {
            uint32_t address;
            memcpy(&address, bytes + 12, sizeof(address));
            return address;
        }
    }
    return 0;
}

static esp_err_t login_throttled(httpd_req_t *req, unsigned seconds)
{
    char retry_after[12];
    snprintf(retry_after, sizeof(retry_after), "%u", seconds);
    httpd_resp_set_status(req, "429 Too Many Requests");
    httpd_resp_set_hdr(req, "Retry-After", retry_after);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "Try again shortly");
}

static esp_err_t login_handler(httpd_req_t *req)
{
    if (!viewer_action(req) || !dashboard_password_set()) {
        return deny(req);
    }
    const uint32_t peer = request_ipv4(req);
    const unsigned wait = login_limits_delay(&login_limits, peer, esp_timer_get_time());
    if (wait) {
        return login_throttled(req, wait);
    }
    char password[DASH_PASSWORD_MAX_BYTES + 1];
    int length = receive_body(req, password, sizeof(password));
    int64_t started = esp_timer_get_time();
    unsigned verification_us = 0;
    bool authenticated = length > 0 && dashboard_password_verify(password, length, &verification_us);
    unsigned verification_ms = verification_us / 1000;
    mbedtls_platform_zeroize(password, sizeof(password));
    if (length < 0) {
        return ESP_FAIL;
    }
    if (!authenticated) {
        login_limits_failed(&login_limits, peer, esp_timer_get_time());
        // A failed attempt is still answered with the client's new wait so the
        // page can tell the user how long to pause instead of retrying blindly.
        return login_throttled(req, login_limits_delay(&login_limits, peer, esp_timer_get_time()));
    }
    login_limits_succeeded(&login_limits, peer);
    char token[DASH_KEY_HEX + 1];
    char cookie[128];
    dashboard_session_start(token);
    snprintf(cookie, sizeof(cookie), "mimamori_view=%s; Path=/; Secure; HttpOnly; SameSite=Strict", token);
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    esp_err_t response = empty_body(req);
    mbedtls_platform_zeroize(token, sizeof(token));
    mbedtls_platform_zeroize(cookie, sizeof(cookie));
    int64_t responded = esp_timer_get_time();
    portENTER_CRITICAL(&lock);
    login_verification_us = verification_us;
    login_request_us = responded - started;
    login_verified_at = responded;
    portEXIT_CRITICAL(&lock);
    ESP_LOGI(TAG, "Dashboard viewer signed in (password verification %u ms, request total %" PRId64 " ms)",
             verification_ms, (esp_timer_get_time() - started) / 1000);
    return response;
}

static esp_err_t logout_handler(httpd_req_t *req)
{
    if (!viewer_action(req)) {
        return deny(req);
    }
    char cookies[192];
    if (read_cookies(req, cookies)) {
        dashboard_session_end(cookies);
    }
    httpd_resp_set_hdr(req, "Set-Cookie", expired_viewer_cookie);
    return empty_body(req);
}

static esp_err_t config_handler(httpd_req_t *req)
{
    if (setup_mode ? !setup_network_reader(req) : !viewer(req)) {
        return deny(req);
    }
    thresholds_t limits;
    uint32_t rev = threshold_settings_get(&limits);
    char body[512],fingerprint[65]={0},ip_url[48]={0};
    const char *firmware_version = "";
#if CONFIG_CSI_LIVE_LOCAL_UPDATE
    if (!setup_mode) firmware_version = local_update_version();
#endif
    dashboard_fingerprint(fingerprint);
    portENTER_CRITICAL(&lock);esp_ip4_addr_t ip={.addr=connection.ip};portEXIT_CRITICAL(&lock);
    if(ip.addr)snprintf(ip_url,sizeof(ip_url),"https://" IPSTR "/",IP2STR(&ip));
    snprintf(body,sizeof(body),"{\"walkLimit\":%u,\"breathLimit\":%u,\"configured\":%s,\"canTune\":true,"
        "\"deviceId\":\"%s\",\"dashboardUrl\":\"%s\",\"ipUrl\":\"%s\",\"tlsSha256\":\"%s\","
        "\"mdns\":\"%s\",\"wifiSaved\":%s,\"motionLimit\":%u,\"thresholdRev\":%lu,\"firmwareVersion\":\"%s\"}",limits.walk,limits.breath,dashboard_password_set()?"true":"false",
        device_id(),device_url(),ip_url,fingerprint,local_discovery_state(),
        (network_configured||direct_mode!=WIFI_DIRECT_OFF)?"true":"false",limits.motion,(unsigned long)rev,firmware_version);
    return json_body(req, body);
}

static esp_err_t password_handler(httpd_req_t *req)
{
    if (!settings_writer(req)) {
        return deny(req);
    }
    char password[DASH_PASSWORD_MAX_BYTES + 1];
    int length = receive_body(req, password, sizeof(password));
    if (setup_mode && length > 0 && dashboard_new_password_valid(password, length))
        setup_network_activity();
    esp_err_t error = length >= 0 ? dashboard_password_save(password, length) : ESP_ERR_INVALID_ARG;
    mbedtls_platform_zeroize(password, sizeof(password));
    if (length < 0) {
        return ESP_FAIL;
    }
    if (error != ESP_OK) {
        return httpd_resp_send_err(req, error == ESP_ERR_INVALID_ARG ? HTTPD_400_BAD_REQUEST : HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Password could not be saved");
    }
    if (!setup_mode) {
        httpd_resp_set_hdr(req, "Set-Cookie", expired_viewer_cookie);
    }
    if (setup_mode) setup_network_activity();
    ESP_LOGI(TAG, "Dashboard viewer password saved");
    return empty_body(req);
}

// All log control operations run on the HTTP server task, including USB
// test requests. Only the sampler runs in parallel. Keep allocation outside
// the critical section and leave room for dashboard and Telegram TLS traffic.
static bool start_debug_log(void)
{
    if (debug_status().session) return true;
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    if (heap_caps_get_free_size(caps) < debug_log_size() + 48 * 1024 ||
        heap_caps_get_largest_free_block(caps) < debug_log_size()) return false;
    uint32_t session = esp_random();
    debug_log_t *log = debug_log_create(esp_timer_get_time() / 1000000, session ? session : 1);
    if (!log || heap_caps_get_free_size(caps) < 48 * 1024 ||
        heap_caps_get_largest_free_block(caps) < 20 * 1024) {
        debug_log_destroy(log);
        return false;
    }
    portENTER_CRITICAL(&debug_lock);
    debug_log = log;
    portEXIT_CRITICAL(&debug_lock);
    return true;
}

static esp_err_t debug_handler(httpd_req_t *req)
{
    if (!viewer_action(req) || !viewer(req)) return deny(req);
    char body[64];
    int n = receive_body(req, body, sizeof(body));
    if (n < 0) return ESP_FAIL;
    debug_status_t status = debug_status();
    uint32_t recipient = log_recipient();
    char stop[24], share[36], unshare[24];
    snprintf(stop, sizeof(stop), "stop %" PRIu32, status.session);
    snprintf(share, sizeof(share), "share %" PRIu32 " %" PRIu32, status.session, recipient);
    snprintf(unshare, sizeof(unshare), "unshare %" PRIu32, status.session);
    if (n == 5 && !memcmp(body, "start", 5)) {
        if (!start_debug_log()) {
            httpd_resp_set_status(req, "503 Service Unavailable");
            return json_body(req, "{\"error\":\"memory\"}");
        }
    } else if (status.session && n == (int)strlen(stop) && !memcmp(body, stop, n)) {
        portENTER_CRITICAL(&debug_lock);
        debug_log_t *old = debug_log;
        debug_log = NULL;
        portEXIT_CRITICAL(&debug_lock);
        debug_log_destroy(old);
    } else if (n > 5 && (!memcmp(body, "share ", 6) || !strncmp(body, "unshare ", 8))) {
        bool enable = recipient && n == (int)strlen(share) && !memcmp(body, share, n);
        bool disable = n == (int)strlen(unshare) && !memcmp(body, unshare, n);
        int64_t now = time(NULL);
        portENTER_CRITICAL(&debug_lock);
        bool ok = (enable || disable) && debug_log_share(debug_log, status.session, enable ? recipient : 0, now);
        portEXIT_CRITICAL(&debug_lock);
        if (!ok) {
            httpd_resp_set_status(req, "409 Conflict");
            return json_body(req, "{\"error\":\"changed\"}");
        }
    } else if (n > 5 && !memcmp(body, "stop ", 5)) {
        httpd_resp_set_status(req, "409 Conflict");
        return json_body(req, "{\"error\":\"changed\"}");
    } else {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid log action");
    }
    status = debug_status();
    recipient = status.session ? log_recipient() : 0;
    char reply[128];
    snprintf(reply, sizeof(reply), "{\"logSession\":%" PRIu32 ",\"logMinutes\":%u,"
             "\"logPrivate\":%" PRIu32 ",\"logShared\":%s}", status.session, status.minutes,
             recipient, recipient && recipient == status.telegram_revision ? "true" : "false");
    return json_body(req, reply);
}

static esp_err_t diagnostics_csv_handler(httpd_req_t *req)
{
    if (!viewer_action(req) || !viewer(req)) return deny(req);
    debug_export_t view;
    if (!device_debug_snapshot(&view, NULL)) {
        httpd_resp_set_status(req, "409 Conflict");
        return json_body(req, "{\"error\":\"empty\"}");
    }
    int64_t boot_utc = telegram_clock_ready() ? time(NULL) - esp_timer_get_time() / 1000000 : 0;
    httpd_resp_set_type(req, "text/csv; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"mamorimi-diagnostics.csv\"");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (httpd_resp_send_chunk(req, debug_csv_header, HTTPD_RESP_USE_STRLEN) != ESP_OK) return ESP_FAIL;
    char chunk[896];
    size_t used = 0;
    for (int64_t i = view.first_minute; i <= view.last_minute; ++i) {
        debug_minute_t row;
        if (!device_debug_read(&view, i, &row, NULL)) return ESP_FAIL;
        int length = debug_csv_row(&view, i, &row, boot_utc, chunk + used, sizeof(chunk) - used);
        if (length < 0) return ESP_FAIL;
        used += length;
        if (sizeof(chunk) - used < DEBUG_CSV_LINE || i == view.last_minute) {
            if (httpd_resp_send_chunk(req, chunk, used) != ESP_OK) return ESP_FAIL;
            used = 0;
        }
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t threshold_response(httpd_req_t *req)
{
    thresholds_t values;
    uint32_t rev = threshold_settings_get(&values);
    char body[128];
    snprintf(body, sizeof(body), "{\"walkLimit\":%u,\"breathLimit\":%u,\"motionLimit\":%u,\"thresholdRev\":%lu}",
             values.walk, values.breath, values.motion, (unsigned long)rev);
    return json_body(req, body);
}

// Only a checked, current, device-generated proposal can be saved. Commands from
// an old tab cannot acknowledge, discard or apply a later trial.
static esp_err_t calibration_handler(httpd_req_t *req)
{
    if (!viewer_action(req) || !viewer(req)) return deny(req);
    char body[40];
    int n = receive_body(req, body, sizeof(body));
    if (n < 0) return ESP_FAIL;
    if (memchr(body, 0, n)) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid action");

    xSemaphoreTake(calibration_mutex, portMAX_DELAY);
    int64_t now = esp_timer_get_time() / 1000000;
    measurement_snapshot_t sample;
    thresholds_t current = read_measurement(&sample);
    uint32_t revision = threshold_settings_get(&current);
    uint32_t id = calibration.status.id;
    bool ok = false, save_error = false;
    if (!strcmp(body, "start")) {
        uint32_t next = esp_random();
        if (sample.threshold_revision == revision)
            ok = calibration_start(&calibration, next ? next : 1, now, &sample, current);
    } else if (id) {
        char walk[24], rest[24], skip[24], cancel[24], apply[24];
        snprintf(rest, sizeof(rest), "walk-rest %" PRIu32, id);
        snprintf(skip, sizeof(skip), "skip %" PRIu32, id);
        snprintf(walk, sizeof(walk), "walk %" PRIu32, id);
        snprintf(cancel, sizeof(cancel), "cancel %" PRIu32, id);
        int len = snprintf(apply, sizeof(apply), "apply %" PRIu32 " ", id);
        if (!strcmp(body, cancel)) ok = calibration_cancel(&calibration, id);
        else if (calibration_check(&calibration, now, sample.link, revision)) {
            if (!strcmp(body, walk) || !strcmp(body, rest))
                ok = calibration_walk(&calibration, id, now, !strcmp(body, rest));
            else if (!strcmp(body, skip)) ok = calibration_skip_rest(&calibration, id, now);
            else if (n == len + 1 && !memcmp(body, apply, len) && body[len] >= '1' && body[len] <= '7') {
                thresholds_t selected;
                if (calibration_selection(&calibration, id, body[len] - '0', current, &selected)) {
                    esp_err_t err = threshold_settings_save(selected, calibration.revision);
                    if (err == ESP_OK) ok = calibration_cancel(&calibration, id);
                    else save_error = err != ESP_ERR_INVALID_STATE;
                }
            }
        }
    }
    xSemaphoreGive(calibration_mutex);
    if (ok) return !strncmp(body, "apply ", 6) ? threshold_response(req) : empty_body(req);
    if (save_error) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Save failed");
    httpd_resp_set_status(req, "409 Conflict");
    return json_body(req, "{\"error\":\"state\"}");
}

static esp_err_t threshold_handler(httpd_req_t *req)
{
    if (!settings_writer(req)) {
        return deny(req);
    }
    char body[40];
    int received = receive_body(req, body, sizeof(body));
    if (received < 0) return ESP_FAIL;
    thresholds_t next;
    uint32_t expected;
    if (!threshold_settings_parse(body, received, &next, &expected))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Expected walk,breath,motion,revision");
    xSemaphoreTake(calibration_mutex, portMAX_DELAY);
    bool checking = calibration_active(&calibration) || calibration.status.phase == CAL_RESULT;
    esp_err_t saved = checking ? ESP_ERR_INVALID_STATE : threshold_settings_save(next, expected);
    xSemaphoreGive(calibration_mutex);
    if (saved == ESP_ERR_INVALID_STATE) {
        httpd_resp_set_status(req, "409 Conflict");
        return json_body(req, checking ? "{\"error\":\"calibration\"}" : "{\"error\":\"changed\"}");
    }
    if (saved != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Save failed");
    }
    return threshold_response(req);
}

static esp_err_t finish_handler(httpd_req_t *req)
{
    return setup_mode ? setup_network_finish_handler(req) : deny(req);
}

static esp_err_t telegram_handler(httpd_req_t *req)
{
    if (setup_mode || !settings_writer(req)) {
        return deny(req);
    }
    if (req->method == HTTP_POST) {
        char command[144];
        int length = receive_body(req, command, sizeof(command));
        esp_err_t result = length > 0 && !memchr(command, '\0', length)
            ? telegram_settings_command(command) : ESP_ERR_INVALID_ARG;
        bool language_change = length > 0 && !strncmp(command, "language ", 9);
        mbedtls_platform_zeroize(command, sizeof(command));
        if (length < 0) {
            return ESP_FAIL;
        }
        if (result == ESP_ERR_INVALID_ARG) {
            httpd_resp_set_status(req, "400 Bad Request");
            return json_body(req, language_change ? "{\"error\":\"language\"}" : "{\"error\":\"tokenFormat\"}");
        }
        if (result == ESP_ERR_INVALID_STATE) {
            httpd_resp_set_status(req, "409 Conflict");
            return json_body(req, "{\"error\":\"state\"}");
        }
        if (result != ESP_OK) {
            httpd_resp_set_status(req, "500 Internal Server Error");
            return json_body(req, "{\"error\":\"device\"}");
        }
    }

    char body[768];
    telegram_settings_status(body, sizeof(body));
    return json_body(req, body);
}

static esp_err_t remote_handler(httpd_req_t *req)
{
    if (setup_mode || !settings_writer(req)) return deny(req);
    telegram_destination_t destination;
    telegram_destination_get(&destination);
    char body[640];
    if (req->method == HTTP_POST) {
        int length = receive_body(req, body, 64);
        if (length < 0) return ESP_FAIL;
        esp_err_t result = memchr(body, '\0', length) ? ESP_ERR_INVALID_ARG : telegram_remote_control(&destination, body);
        if (result != ESP_OK) return httpd_resp_send_err(req,
            result == ESP_ERR_INVALID_ARG || result == ESP_ERR_INVALID_STATE ? HTTPD_400_BAD_REQUEST : HTTPD_500_INTERNAL_SERVER_ERROR,
            "Remote settings could not be saved");
    }
    telegram_remote_status(&destination, body, sizeof(body));
    return json_body(req, body);
}

static esp_err_t notification_handler(httpd_req_t *req)
{
    if (setup_mode || !settings_writer(req)) {
        return deny(req);
    }
    char body[640];
    if (req->method == HTTP_POST) {
        int received = receive_body(req, body, sizeof(body));
        if (received < 0) return ESP_FAIL;
        esp_err_t result = notification_plan_parse_save(body, (size_t)received);
        if (result == ESP_ERR_INVALID_ARG)
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid notification settings");
        if (result == ESP_ERR_INVALID_STATE) {
            httpd_resp_set_status(req, "409 Conflict");
            return json_body(req, "{\"error\":\"changed\"}");
        }
        if (result != ESP_OK) {
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Notification settings could not be saved");
        }
    }
    notification_monitor_status(body, sizeof(body));
    return json_body(req, body);
}

static esp_err_t travel_handler(httpd_req_t *req)
{
    if (setup_mode || !settings_writer(req)) return deny(req);
    char body[640];
    int received = receive_body(req, body, sizeof(body));
    if (received < 0) return ESP_FAIL;
    esp_err_t result = notification_travel_parse_save(body, received);
    if (result == ESP_ERR_INVALID_ARG) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Choose a future return time");
    }
    if (result == ESP_ERR_INVALID_STATE) {
        httpd_resp_set_status(req, "409 Conflict");
        return json_body(req, telegram_clock_ready() ? "{\"error\":\"changed\"}" : "{\"error\":\"clock\"}");
    }
    if (result != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Travel settings could not be saved");
    }
    notification_monitor_status(body, sizeof(body));
    return json_body(req, body);
}

#if CONFIG_CSI_LIVE_USB_DEBUG_LOG
static httpd_handle_t debug_server;

static void print_log_status(void)
{
    debug_status_t s = debug_status();
    printf("MAMORIMI_LOG {\"active\":%s,\"minutes\":%u}\n",
           s.session ? "true" : "false", s.minutes);
    fflush(stdout);
}

static void usb_start_log(void *arg)
{
    (void)arg;
    start_debug_log();
    print_log_status();
}
#endif

static void start_server(void)
{
    dashboard_tls_t tls = {0};
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(dashboard_tls_get(&tls));
    if (!setup_mode) {
        config.httpd.task_priority = DASHBOARD_PRIORITY;
        config.servercert = tls.cert;
        config.servercert_len = tls.cert_length;
        config.prvtkey_pem = tls.key;
        config.prvtkey_len = tls.key_length;
    }
    config.httpd.max_open_sockets = 2;
    config.httpd.recv_wait_timeout = 3;
    config.httpd.send_wait_timeout = 3;
    static const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = index_handler},
        {.uri = "/locale", .method = HTTP_GET, .handler = locale_handler},
        {.uri = "/api/session", .method = HTTP_GET, .handler = session_handler},
        {.uri = "/api/viewer/login", .method = HTTP_POST, .handler = login_handler},
        {.uri = "/api/viewer/logout", .method = HTTP_POST, .handler = logout_handler},
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_handler},
        {.uri = "/api/debug-log", .method = HTTP_POST, .handler = debug_handler},
        {.uri = "/api/diagnostics.csv", .method = HTTP_GET, .handler = diagnostics_csv_handler},
        {.uri = "/api/config", .method = HTTP_GET, .handler = config_handler},
#if CONFIG_CSI_LIVE_LOCAL_UPDATE
        {.uri = "/api/firmware/update", .method = HTTP_POST, .handler = local_update_handler},
#endif
        {.uri = "/api/setup/password", .method = HTTP_POST, .handler = password_handler},
        {.uri = "/api/setup/finish", .method = HTTP_POST, .handler = finish_handler},
        {.uri = "/api/thresholds", .method = HTTP_POST, .handler = threshold_handler},
        {.uri = "/api/calibration", .method = HTTP_POST, .handler = calibration_handler},
        {.uri = "/api/telegram", .method = HTTP_GET, .handler = telegram_handler},
        {.uri = "/api/telegram", .method = HTTP_POST, .handler = telegram_handler},
        {.uri = "/api/notification/rules", .method = HTTP_GET, .handler = notification_handler},
        {.uri = "/api/notification/rules", .method = HTTP_POST, .handler = notification_handler},
        {.uri = "/api/telegram/remote", .method = HTTP_GET, .handler = remote_handler},
        {.uri = "/api/telegram/remote", .method = HTTP_POST, .handler = remote_handler},
        {.uri = "/api/notification/travel", .method = HTTP_POST, .handler = travel_handler},
    };
    static const httpd_uri_t setup_routes[] = {
        {.uri="/",.method=HTTP_GET,.handler=index_handler},
        {.uri="/generate_204",.method=HTTP_GET,.handler=setup_network_probe_handler},
        {.uri="/gen_204",.method=HTTP_GET,.handler=setup_network_probe_handler},
        {.uri="/locale",.method=HTTP_GET,.handler=locale_handler},
        {.uri="/api/session",.method=HTTP_GET,.handler=session_handler},
        {.uri="/api/config",.method=HTTP_GET,.handler=config_handler},
        {.uri="/api/setup/password",.method=HTTP_POST,.handler=password_handler},
        {.uri="/api/setup/network",.method=HTTP_GET,.handler=setup_network_handler},
        {.uri="/api/setup/network",.method=HTTP_POST,.handler=setup_network_handler},
        {.uri="/api/setup/direct",.method=HTTP_GET,.handler=setup_direct_handler},
        {.uri="/api/setup/direct",.method=HTTP_POST,.handler=setup_direct_handler},
        {.uri="/api/setup/network/cancel",.method=HTTP_POST,.handler=setup_network_cancel_handler},
        {.uri="/api/setup/finish",.method=HTTP_POST,.handler=finish_handler},
    };
    const httpd_uri_t *active_routes = setup_mode ? setup_routes : routes;
    unsigned count = setup_mode ? sizeof(setup_routes) / sizeof(setup_routes[0])
                                : sizeof(routes) / sizeof(routes[0]);
    config.httpd.max_uri_handlers = count;
    httpd_handle_t server = NULL;
    if (setup_mode) {
        config.httpd.server_port = 80;
        config.httpd.open_fn = setup_network_accept;
        ESP_ERROR_CHECK(httpd_start(&server, &config.httpd));
    } else {
        ESP_ERROR_CHECK(httpd_ssl_start(&server, &config));
    }
    for (unsigned i=0;i<count;++i) {
        esp_err_t (*handler)(httpd_req_t *)=active_routes[i].handler;
        if (!setup_mode && direct_mode!=WIFI_DIRECT_OFF &&
            (handler==telegram_handler || handler==remote_handler || handler==notification_handler || handler==travel_handler))
            continue;
        ESP_ERROR_CHECK(httpd_register_uri_handler(server,&active_routes[i]));
    }
    if (setup_mode) {
        setup_network_start_portal();
        ESP_LOGI(TAG, "Setup HTTP ready; minimum heap %u bytes", (unsigned)esp_get_minimum_free_heap_size());
        return;
    }
#if CONFIG_CSI_LIVE_USB_DEBUG_LOG
    debug_server = server;
#endif
    ESP_LOGI(TAG,"Dashboard stable URL: %s",device_url());
    uint8_t digest[32];
    if (!mbedtls_sha256(tls.cert, tls.cert_length, digest, 0)) {
        char fingerprint[65];
        for (unsigned i = 0; i < sizeof(digest); ++i) {
            snprintf(fingerprint + 2 * i, 3, "%02x", (unsigned)digest[i]);
        }
        ESP_LOGI(TAG, "Dashboard TLS SHA-256: %s", fingerprint);
    }
    ESP_LOGI(TAG, "Dashboard HTTPS ready; minimum heap %u bytes", (unsigned)esp_get_minimum_free_heap_size());
}

// Accept the router only if it is also a DNS server on this station's lease.
// In particular, never send measurement queries to a public resolver.
static bool gateway_offers_dns(const ip_event_got_ip_t *event)
{
    const esp_netif_ip_info_t *info = &event->ip_info;
    const esp_netif_dns_type_t servers[] = {ESP_NETIF_DNS_MAIN, ESP_NETIF_DNS_BACKUP};
    for (size_t i = 0; i < sizeof(servers) / sizeof(servers[0]); ++i) {
        esp_netif_dns_info_t dns;
        if (esp_netif_get_dns_info(event->esp_netif, servers[i], &dns) == ESP_OK &&
            dns.ip.type == ESP_IPADDR_TYPE_V4 &&
            dns_probe_allowed(ntohl(info->ip.addr), ntohl(info->netmask.addr),
                              ntohl(info->gw.addr), ntohl(dns.ip.u_addr.ip4.addr))) return true;
    }
    return false;
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (setup_mode) { setup_network_event(base,id,data); return; }
    if (direct_mode==WIFI_DIRECT_HOST) {
        if (base==WIFI_EVENT && id==WIFI_EVENT_AP_STADISCONNECTED) {
            const wifi_event_ap_stadisconnected_t *event=data;
            portENTER_CRITICAL(&lock);
            if (!connection.peer_ip || !memcmp(event->mac,connection.peer_mac,sizeof(connection.peer_mac))) {
                connection.peer_ip=0;
                ++connection.epoch;
            }
            portEXIT_CRITICAL(&lock);
        } else if (base==IP_EVENT && id==IP_EVENT_AP_STAIPASSIGNED) {
            ESP_LOGI(TAG,"Direct Wi-Fi client received an IP address");
        }
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        ESP_LOGI(TAG, "Setup Wi-Fi client connected");
    } else if (base == IP_EVENT && id == IP_EVENT_AP_STAIPASSIGNED) {
        ESP_LOGI(TAG, "Setup Wi-Fi client received an IP address");
    } else if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
        int64_t seconds = esp_timer_get_time() / 1000000;
        portENTER_CRITICAL(&lock);
        connection.peer_ip = 0;
        connection.ip = 0;
        ++connection.epoch;
        if (id == WIFI_EVENT_STA_START) wifi_retry_start(&wifi_retry, seconds);
        else wifi_retry_failed(&wifi_retry, seconds);
        portEXIT_CRITICAL(&lock);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        int64_t seconds = esp_timer_get_time() / 1000000;
        portENTER_CRITICAL(&lock);
        connection.peer_ip = 0;
        connection.ip = 0;
        ++connection.epoch;
        wifi_retry_lost_ip(&wifi_retry, seconds);
        portEXIT_CRITICAL(&lock);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
            return;
        }
        bool eligible = direct_mode == WIFI_DIRECT_OFF && gateway_offers_dns(event);
        portENTER_CRITICAL(&lock);
        wifi_retry_connected(&wifi_retry);
        bool changed = connection.peer_ip != event->ip_info.gw.addr || memcmp(connection.peer_mac, ap.bssid, 6);
        changed |= connection.dns_eligible != eligible || connection.ip != event->ip_info.ip.addr;
        connection.dns_eligible = eligible;
        connection.ip = event->ip_info.ip.addr;
        if (changed) {
            ++connection.epoch;
            connection.peer_ip = event->ip_info.gw.addr;
            memcpy(connection.peer_mac, ap.bssid, 6);
        }
        portEXIT_CRITICAL(&lock);
        ESP_LOGI(TAG, "Dashboard URL: https://" IPSTR "/", IP2STR(&event->ip_info.ip));
    }
}

static void retry_wifi(int64_t seconds)
{
    portENTER_CRITICAL(&lock);
    wifi_retry_action_t action = wifi_retry_step(&wifi_retry, seconds);
    portEXIT_CRITICAL(&lock);
    if (action == WIFI_RETRY_DISCONNECT) {
        portENTER_CRITICAL(&lock);
        connection.peer_ip = 0;
        connection.ip = 0;
        ++connection.epoch;
        portEXIT_CRITICAL(&lock);
        ESP_LOGW(TAG, "Wi-Fi/DHCP connection timed out; retrying without clearing settings");
        esp_wifi_disconnect();
    } else if (action == WIFI_RETRY_CONNECT) {
        esp_err_t error = esp_wifi_connect();
        if (error != ESP_OK) {
            portENTER_CRITICAL(&lock);
            wifi_retry_failed(&wifi_retry, seconds);
            portEXIT_CRITICAL(&lock);
            ESP_LOGW(TAG, "Wi-Fi retry deferred: %s", esp_err_to_name(error));
        }
    }
}

static uint32_t bin_now(void)
{
    return (uint32_t)(esp_timer_get_time() / MEASUREMENT_BIN_US);
}

static void csi_receive(void *ctx, wifi_csi_info_t *info)
{
    (void)ctx;
    dev_csi_count(DEV_CALLBACK);
    if (!info || !info->buf || info->len < CSI_BYTES || info->rx_ctrl.cwb
        || info->rx_ctrl.secondary_channel || memcmp(info->dmac, interface_mac, 6)) {
        dev_csi_count(DEV_REJECTED);
        return;
    }
    portENTER_CRITICAL(&lock);
    connection_t link = connection;
    portEXIT_CRITICAL(&lock);
    if (!link.peer_ip || memcmp(link.peer_mac, info->mac, 6)) {
        dev_csi_count(DEV_REJECTED);
        return;
    }
    const wifi_pkt_rx_ctrl_t *rx = &info->rx_ctrl;
    measurement_frame_t frame = {.epoch = link.epoch, .bin = bin_now(), .profile = {
        .length = rx->sig_len, .channel = rx->channel, .mode = rx->sig_mode,
        .rate = rx->sig_mode ? rx->mcs : rx->rate, .stbc = rx->stbc, .antenna = rx->ant,
    }};
    memcpy(frame.lltf, info->buf, sizeof(frame.lltf));
#if CONFIG_CSI_LIVE_DEV_METRICS
    BaseType_t queued = xQueueSend(frames, &frame, 0);
    dev_csi_count(queued == pdPASS ? DEV_QUEUED : DEV_QUEUE_DROP);
#else
    xQueueSend(frames, &frame, 0);
#endif
}

static void wifi_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    bool ap_mode=setup_mode || direct_mode==WIFI_DIRECT_HOST;
    esp_netif_t *wifi = ap_mode ? esp_netif_create_default_wifi_ap() : esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(wifi == NULL ? ESP_ERR_NO_MEM : ESP_OK);
    if (setup_mode) ESP_ERROR_CHECK(esp_netif_create_default_wifi_sta()==NULL?ESP_ERR_NO_MEM:ESP_OK);
    if (!setup_mode && direct_mode!=WIFI_DIRECT_OFF) {
        esp_netif_ip_info_t address={
            .ip.addr=inet_addr(ap_mode?WIFI_DIRECT_GATEWAY:WIFI_DIRECT_SENSOR_IP),
            .gw.addr=inet_addr(WIFI_DIRECT_GATEWAY),
            .netmask.addr=inet_addr("255.255.255.0"),
        };
        if (ap_mode) ESP_ERROR_CHECK(esp_netif_dhcps_stop(wifi));
        else ESP_ERROR_CHECK(esp_netif_dhcpc_stop(wifi));
        ESP_ERROR_CHECK(esp_netif_set_ip_info(wifi,&address));
        // IDF v5.5.7 leases .2 through .101 on this subnet. The sensor's .250 is reserved.
        if (ap_mode) {
            ESP_ERROR_CHECK(esp_netif_dhcps_start(wifi));
            portENTER_CRITICAL(&lock);
            connection.ip=address.ip.addr;
            portEXIT_CRITICAL(&lock);
        }
    }
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    if (ap_mode) {
        wifi_credentials_t network={0};
        if (setup_mode) {
            strcpy(network.ssid,device_ap_name());
            ESP_ERROR_CHECK(dashboard_ap_password(network.password));
        } else ESP_ERROR_CHECK(setup_direct_credentials(&network));
        wifi_config_t ap = {
            .ap = {
                .channel = 6,
                .max_connection = setup_mode?2:4,
                .authmode = WIFI_AUTH_WPA2_PSK,
            },
        };
        memcpy(ap.ap.ssid,network.ssid,strlen(network.ssid));
        memcpy(ap.ap.password,network.password,strlen(network.password));
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
        ESP_ERROR_CHECK(esp_wifi_get_mac(WIFI_IF_AP, interface_mac));
        ESP_ERROR_CHECK(esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20));
        ESP_ERROR_CHECK(esp_wifi_start());
        ESP_LOGI(TAG, "%s Wi-Fi: %s",setup_mode?"Setup":"Direct",(const char *)ap.ap.ssid);
        if (setup_mode) {
            ESP_LOGI(TAG, "Private setup card: run qr-label.py --port PORT --setup during this setup window");
            ESP_LOGI(TAG, "Setup URL: http://192.168.4.1/");
        }
        mbedtls_platform_zeroize(&network,sizeof(network));
        mbedtls_platform_zeroize(ap.ap.password, sizeof(ap.ap.password));
        if (setup_mode) return;
        ESP_LOGI(TAG,"Dashboard URL: https://" WIFI_DIRECT_GATEWAY "/");
    } else {
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA,direct_mode==WIFI_DIRECT_SENSOR?&direct_wifi:&saved_wifi));
        ESP_ERROR_CHECK(esp_wifi_get_mac(WIFI_IF_STA, interface_mac));
        ESP_ERROR_CHECK(esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20));
        ESP_ERROR_CHECK(esp_wifi_start());
        ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    }

    const wifi_csi_config_t csi = {
        .lltf_en = true,
        .htltf_en = true,
        .stbc_htltf2_en = true,
        .ltf_merge_en = true,
    };
    // Only packets from the selected peer to this interface are accepted.
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous(false));
    ESP_ERROR_CHECK(esp_wifi_set_csi_config(&csi));
    ESP_ERROR_CHECK(esp_wifi_set_csi_rx_cb(csi_receive, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_csi(true));
}

// CSI analysis can occupy the C3 for longer than one probe interval.
// Keep pacing independent of the capture loop, with one owner for both protocols.
static void wake_probe_task(void *task)
{
    xTaskNotifyGive((TaskHandle_t)task);
}

static void probe_task(void *arg)
{
    (void)arg;
    esp_timer_handle_t timer;
    const esp_timer_create_args_t wake = {
        .callback = wake_probe_task, .arg = xTaskGetCurrentTaskHandle(), .name = "probe_due"
    };
    ESP_ERROR_CHECK(esp_timer_create(&wake, &timer));
    measurement_probe_t probe = {.fd = -1};
    for (;;) {
        portENTER_CRITICAL(&lock);
        connection_t link = connection;
        portEXIT_CRITICAL(&lock);
        int64_t due_us = measurement_probe_step(&probe, link.epoch, link.ip, link.peer_ip,
                                                link.dns_eligible);
        portENTER_CRITICAL(&lock);
        probe_status.epoch = link.epoch;
        probe_status.active = probe.dns_active;
        probe_status.sent = probe.window.sent;
        probe_status.replies = probe.window.replies;
        portEXIT_CRITICAL(&lock);
        if (!due_us) {
            vTaskDelay(pdMS_TO_TICKS(40));
            continue;
        }
        int64_t delay = due_us - esp_timer_get_time();
        if (delay > 0 && esp_timer_start_once(timer, delay) == ESP_OK) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        } else {
            vTaskDelay(1);
        }
    }
}

static void check_setup_button(int64_t *pressed_at)
{
    int64_t now = esp_timer_get_time();
    if (gpio_get_level(boot_gpio) == 0) {
        if (!*pressed_at) {
            *pressed_at = now;
        }
        return;
    }
    if (*pressed_at && now - *pressed_at >= 5000000) {
        requested_mode = boot_setup;
        esp_restart();
    }
    *pressed_at = 0;
}

static void print_label_info(bool include_setup)
{
    if(include_setup && !setup_mode){puts("MAMORIMI_QR_ERROR setup_required");return;}
    char fingerprint[65],ip_url[48]={0},password[DASH_KEY_HEX+1]={0};
    dashboard_tls_t tls;
    if(!dashboard_fingerprint(fingerprint)){
        if(dashboard_tls_get(&tls)!=ESP_OK || !dashboard_fingerprint(fingerprint)){puts("MAMORIMI_QR_ERROR identity_unavailable");return;}
    }
    portENTER_CRITICAL(&lock);esp_ip4_addr_t ip={.addr=connection.ip};portEXIT_CRITICAL(&lock);
    if(ip.addr)snprintf(ip_url,sizeof(ip_url),"https://" IPSTR "/",IP2STR(&ip));
    if(include_setup && dashboard_ap_password(password)!=ESP_OK){puts("MAMORIMI_QR_ERROR identity_unavailable");return;}
    wifi_credentials_t direct={0};
    if(include_setup && setup_direct_credentials(&direct)!=ESP_OK){
        mbedtls_platform_zeroize(password,sizeof(password));puts("MAMORIMI_QR_ERROR identity_unavailable");return;
    }
    printf("MAMORIMI_QR {\"version\":1,\"deviceId\":\"%s\",\"dashboardUrl\":\"%s\","
           "\"ipUrl\":\"%s\",\"tlsSha256\":\"%s\",\"wifiSaved\":%s,\"homeConnected\":%s,\"setupSsid\":\"%s\",\"setupPassword\":\"%s\","
           "\"directSsid\":\"%s\",\"directPassword\":\"%s\"}\n",
           device_id(),device_url(),ip_url,fingerprint,(network_configured||direct_mode!=WIFI_DIRECT_OFF)?"true":"false",
           (!setup_mode && direct_mode==WIFI_DIRECT_OFF && ip.addr)?"true":"false",
           include_setup?device_ap_name():"",password,direct.ssid,direct.password);
    fflush(stdout);mbedtls_platform_zeroize(password,sizeof(password));
    mbedtls_platform_zeroize(&direct,sizeof(direct));
}

// Derive five times with the built-in dummy password and salt to compare the
// unchanged PBKDF2-HMAC-SHA256 parameters between builds on the device.
static void print_bench(void)
{
    for (unsigned i = 0; i < 5; ++i) {
        unsigned elapsed_us = 0;
        bool ok = dashboard_password_benchmark(&elapsed_us);
        printf("MAMORIMI_BENCH {\"run\":%u,\"ms\":%u,\"ok\":%s}\n", i + 1,
               (unsigned)(elapsed_us / 1000), ok ? "true" : "false");
    }
    fflush(stdout);
}

// USB console commands. "perf" prints the counters used by the performance
// measurements; it never contains a password, a Bot token, a cookie or a URL
// that carries a token.
static void print_perf(void)
{
    telegram_reuse_t reuse;
    telegram_reuse_stats(&reuse);
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&lock);
    int64_t verification = login_verification_us, request = login_request_us, verified_at = login_verified_at;
    portEXIT_CRITICAL(&lock);
    bool logged_in = verification > 0;
#if CONFIG_CSI_LIVE_DEV_METRICS
    char metrics[DEV_METRICS_JSON_SIZE];
    dev_metrics_json(metrics);
#endif
    printf("MAMORIMI_PERF {\"uptimeMs\":%" PRId64 ",\"loginVerificationMs\":%u,\"loginRequestMs\":%u,"
           "\"loginVerifiedAtMs\":%" PRId64 ",\"freeHeap\":%u,\"minHeap\":%u,"
           "\"mainStackFree\":%u,\"telegramStackFree\":%u"
#if CONFIG_CSI_LIVE_DEV_METRICS
           "%s"
#endif
           ",\"reuseAttempts\":%u,\"reuseShared\":%u,\"reuseDiscarded\":%u}\n",
           now / 1000, (unsigned)(verification / 1000), (unsigned)(request / 1000),
           logged_in ? verified_at / 1000 : (int64_t)-1,
           (unsigned)esp_get_free_heap_size(), (unsigned)esp_get_minimum_free_heap_size(),
           (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)),
           (unsigned)telegram_settings_min_stack(),
#if CONFIG_CSI_LIVE_DEV_METRICS
           metrics,
#endif
           reuse.attempts, reuse.reused, reuse.discarded);
    fflush(stdout);
}

// No signal values or identifiers are exposed through the USB console.
static void print_csi_health(void)
{
    if (setup_mode || direct_mode != WIFI_DIRECT_OFF) return;
    measurement_snapshot_t sample;
    read_measurement(&sample);
    recovery_status_t notification;
    power_recovery_status(&notification);
    printf("MAMORIMI_CSI {\"second\":%" PRId64 ",\"epoch\":%" PRIu32
           ",\"dns\":%u,\"sent\":%" PRIu32 ",\"replies\":%" PRIu32
           ",\"received\":%u,\"pps\":%u,\"otherRate\":%u,\"bins\":%u,\"initialRateBins\":%u,"
           "\"isolated\":%u,\"processingUs\":%" PRId64 ",\"improvedDetection\":%d,"
           "\"valid\":%u,\"stable\":%u,\"ready\":%u,\"required\":%u,\"notifyStable\":%u}\n",
           sample.second, sample.link.epoch, sample.link.dns_active,
           sample.link.dns_active ? sample.link.dns_sent : 0,
           sample.link.dns_active ? sample.link.dns_replies : 0,
           sample.counts.received, sample.counts.accepted, sample.counts.other_rate,
           (unsigned)__builtin_popcount(sample.counts.bins),
           (unsigned)__builtin_popcount(sample.counts.initial_rate_bins),
           sample.detection.isolated, sample.processing_us, IMPROVED_DETECTION,
           sample.valid, sample.stable_seconds, sample.ready,
           sample.required_seconds ? sample.required_seconds : RECOVERY_STABLE_SECONDS,
           notification.stable_seconds);
    fflush(stdout);
}

static void print_storage_status(const char *state)
{
    printf("MAMORIMI_STORAGE {\"version\":1,\"state\":\"%s\"}\n", state);
    fflush(stdout);
}

static void console_command(const char *command)
{
    bool qr_info = !strcmp(command, "qr-info");
    bool qr_setup = !strcmp(command, "qr-setup");
    if (storage_status == USER_STORAGE_READY && (qr_info || qr_setup)) {
        print_label_info(qr_setup);
    } else if (!strcmp(command, "nvs-status") || qr_info || qr_setup) {
        static const char *const states[] = {
            [USER_STORAGE_RECOVERY] = "recovery_required",
            [USER_STORAGE_ACTIVATION] = "activation_required",
            [USER_STORAGE_REUSE] = "reuse_required",
            [USER_STORAGE_READY] = "ready",
        };
        print_storage_status(states[storage_status]);
    } else if (storage_status == USER_STORAGE_READY) {
        if (!strcmp(command, "perf")) print_perf();
        else if (!strcmp(command, "csi-health")) print_csi_health();
#if CONFIG_CSI_LIVE_DEV_METRICS
        else if (!setup_mode && !strcmp(command, "csi-diag")) {
            // This task publishes the original timestamp. A reader's validated
            // copy can already have been cleared by a stale sample or new link.
            dev_csi_print(latest_measurement.published_us);
        }
#endif
#if CONFIG_CSI_LIVE_USB_DEBUG_LOG
        else if (debug_server && !strcmp(command, "log-status")) print_log_status();
        else if (debug_server && !strcmp(command, "log-start")) {
            if (httpd_queue_work(debug_server, usb_start_log, NULL) != ESP_OK)
                print_log_status();
        }
#endif
        else if (!strcmp(command, "bench")) print_bench();
    } else if ((storage_status == USER_STORAGE_ACTIVATION && !strcmp(command, "nvs-protect")) ||
               (storage_status == USER_STORAGE_REUSE && !strcmp(command, "nvs-reuse"))) {
        print_storage_status("migrating");
        esp_err_t err = user_storage_activate(storage_status == USER_STORAGE_REUSE);
        if (err == ESP_OK) {
            storage_check_requested = true;
        } else {
            storage_status = USER_STORAGE_RECOVERY;
            ESP_LOGE(TAG, "Settings protection activation failed (%s)", esp_err_to_name(err));
            print_storage_status("recovery_required");
        }
    }
}

static void poll_console(void)
{
    static char command[16];static unsigned length;static bool overflow;
    if(!console_enabled)return;
    char ch;
    for(unsigned i=0;i<32 && read(STDIN_FILENO,&ch,1)==1;++i){
        if(ch=='\r' || ch=='\n'){
            command[length]=0;
            if(!overflow)console_command(command);
            length=0;overflow=false;
            if(storage_check_requested)return;
        }else if(length<sizeof(command)-1)command[length++]=ch;
        else overflow=true;
    }
}

static void setup_loop(void)
{
    int64_t button_since=0;
    for (;;) {
        poll_console(); check_setup_button(&button_since);
        setup_exit_t result=setup_network_tick();
        if (result!=SETUP_STAY) {
            requested_mode=result==SETUP_RETURN_TO_MEASUREMENT?boot_view:boot_wait;
            ESP_LOGI(TAG,"Setup window closed; %s",result==SETUP_RETURN_TO_MEASUREMENT?"returning to measurement":"waiting for BOOT");
            esp_restart();
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static idle_diagnostics_t tick_notifications(void)
{
    // Revalidate the link without overwriting the original debug sample.
    measurement_snapshot_t sample;
    read_measurement(&sample);
    bool connected = sample.link.connected;
    bool notify = power_recovery_tick(sample.second, sample.link.epoch, connected,
                                      telegram_clock_ready(), sample.valid);
    idle_diagnostics_t idle = notification_monitor_sample(&sample, notify);
    telegram_settings_tick(sample.second, connected);
    return idle;
}

static void capture_loop(void)
{
    measurement_t meter;
    measurement_init(&meter);
    int64_t processing_us = 0;
    vTaskPrioritySet(NULL, CAPTURE_PRIORITY);
    if (xTaskCreate(probe_task, "csi_probes", 4608, NULL, PROBE_PRIORITY, NULL) != pdPASS) abort();
    int64_t button_since = 0;

    for (;;) {
        check_setup_button(&button_since);
        poll_console();
        measurement_frame_t frame;
        bool received = xQueueReceive(frames, &frame, pdMS_TO_TICKS(40)) == pdTRUE;
        portENTER_CRITICAL(&lock);
        measurement_link_t link = measurement_link_locked();
        portEXIT_CRITICAL(&lock);
#if CONFIG_CSI_LIVE_LOCAL_UPDATE
        // A direct-mode host can finish boot before a phone joins.
        local_update_confirm_boot(link.has_ip);
#endif
        measurement_snapshot_t sample;
        int64_t started_us = esp_timer_get_time();
        measurement_event_t event = measurement_step(&meter, started_us, link, received ? &frame : NULL, &sample);
        thresholds_t limits = {0};
        if (event == MEASUREMENT_SECOND) {
            uint32_t revision = threshold_settings_get(&limits);
            sample.threshold_revision = revision;
            xSemaphoreTake(calibration_mutex, portMAX_DELAY);
            sample.calibrating = calibration_tick(&calibration, &sample);
            xSemaphoreGive(calibration_mutex);
            measurement_decide(&meter, &sample, limits, revision);
        }
        // Elapsed work between publications, including preemption and
        // threshold access. Exclude the receive wait and Telegram traffic.
        processing_us += esp_timer_get_time() - started_us;
        if (event == MEASUREMENT_WAIT) continue;
        if (event == MEASUREMENT_SECOND) sample.processing_us = processing_us;
        processing_us = 0;
        // Direct mode displays live scores without the home monitoring timer.
        if (direct_mode != WIFI_DIRECT_OFF) {
            sample.ready = false;
            sample.stable_seconds = 0;
        }
        portENTER_CRITICAL(&lock);
        latest_measurement = sample;
        portEXIT_CRITICAL(&lock);
        if (event != MEASUREMENT_SECOND) continue;
        idle_diagnostics_t idle = {.missing = !sample.valid};
        if (direct_mode != WIFI_DIRECT_HOST) retry_wifi(sample.second);
        if (direct_mode == WIFI_DIRECT_OFF) {
            if (link.connected) local_discovery_tick();
            idle = tick_notifications();
        }
        record_debug_sample(&sample, limits, idle);
    }
}

static void open_user_storage(void)
{
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    // The default USB Serial/JTAG backend polls the hardware FIFO without
    // waiting. In IDF 5.5.7, setting O_NONBLOCK skips that poll and checks
    // only the RX ring buffer of the optional driver, which we don't install.
    console_enabled = true;
#else
    int flags = fcntl(STDIN_FILENO, F_GETFL);
    console_enabled = flags >= 0 && fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
    for (;;) {
        nvs_handle_t identity;
        storage_check_requested = false;
        esp_err_t err = user_storage_open(&settings, &identity, &storage_status);
        if (err == ESP_OK && storage_status == USER_STORAGE_READY) {
            err = dashboard_access_init(settings, identity);
            if (err == ESP_OK) return;
            nvs_close(identity);
            nvs_close(settings);
            storage_status = USER_STORAGE_RECOVERY;
        }
#if CONFIG_CSI_LIVE_LOCAL_UPDATE
        local_update_fail_boot();
#endif
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Settings storage unavailable (%s)", esp_err_to_name(err));
        } else {
            ESP_LOGI(TAG, "Settings protection needs USB activation. Query with nvs-status.");
        }
        do {
            poll_console();
            vTaskDelay(pdMS_TO_TICKS(100));
        } while (!storage_check_requested);
    }
}

void app_main(void)
{
#if CONFIG_CSI_LIVE_LOCAL_UPDATE
    local_update_check_boot();
#endif
    open_user_storage();
    ESP_ERROR_CHECK(device_identity_init());
    esp_err_t network=wifi_settings_load(settings,&saved_wifi);
    if(network!=ESP_OK && network!=ESP_ERR_NOT_FOUND) ESP_LOGW(TAG,"Saved Wi-Fi unreadable; opening setup without clearing other settings");
    network_configured=network==ESP_OK;
    if(wifi_direct_load(settings,&direct_mode,&direct_wifi)!=ESP_OK)
        ESP_LOGW(TAG,"Saved direct mode unreadable; checking saved home Wi-Fi");
    ESP_LOGI(TAG,"Saved Wi-Fi migration: %s",network_configured?"verified":"not saved");
    // RTC_NOINIT is not a valid mode request after a power-on or brownout.
    uint32_t mode = esp_reset_reason() == ESP_RST_SW ? requested_mode : 0;
    bool ready=(network_configured || direct_mode!=WIFI_DIRECT_OFF) && dashboard_password_set();
    bool waiting=mode==boot_wait && !ready;
    setup_mode = !waiting && (!ready || mode==boot_setup);
#if CONFIG_CSI_LIVE_LOCAL_UPDATE
    if (waiting || setup_mode) local_update_fail_boot();
#endif
    requested_mode = 0;
    const gpio_config_t button={.pin_bit_mask=1ULL<<boot_gpio,.mode=GPIO_MODE_INPUT,.pull_up_en=GPIO_PULLUP_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&button));
    if (waiting) {
        ESP_LOGI(TAG,"Setup timed out. Hold BOOT for 5 seconds and release to reopen setup Wi-Fi.");
        int64_t pressed=0;
        for (;;) { check_setup_button(&pressed); vTaskDelay(pdMS_TO_TICKS(100)); }
    }
    ESP_ERROR_CHECK(threshold_settings_init(settings));
    login_limits_init(&login_limits);

    if (!setup_mode) {
        calibration_mutex = xSemaphoreCreateMutex();
        ESP_ERROR_CHECK(calibration_mutex ? ESP_OK : ESP_ERR_NO_MEM);
        frames = xQueueCreate(12, sizeof(measurement_frame_t));
        ESP_ERROR_CHECK(frames == NULL ? ESP_ERR_NO_MEM : ESP_OK);
    }
    wifi_start();
    if (setup_mode) ESP_ERROR_CHECK(setup_network_init(settings,&saved_wifi,network_configured,direct_mode));
    if (!setup_mode && direct_mode==WIFI_DIRECT_OFF) {
        telegram_settings_init(settings);
        notification_monitor_init(settings);
        ESP_ERROR_CHECK(telegram_remote_init(settings));
        ESP_ERROR_CHECK(power_recovery_init());
    }
    start_server();
    ESP_LOGI(TAG,"Main task minimum stack: %u bytes",(unsigned)(uxTaskGetStackHighWaterMark(NULL)*sizeof(StackType_t)));
    if (setup_mode) setup_loop();
    capture_loop();
}

/* SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (c) 2026 riosagg
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
