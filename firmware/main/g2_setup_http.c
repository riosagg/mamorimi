#include "g2_setup_http.h"

#include <inttypes.h>
#include <string.h>

#include "esp_random.h"
#include "esp_wifi.h"
#include "g0.h"
#include "mbedtls/constant_time.h"
#include "mbedtls/platform_util.h"

#define SESSION_COOKIE "mimamori_setup"
#define SESSION_IDLE_S (10U * 60)
#define LOGIN_ATTEMPT_LIMIT 5
#define LOGIN_RETRY_S 60
#define FORM_TYPE "application/x-www-form-urlencoded"

extern const char g2_setup_html[] asm("_binary_g2_setup_html_start");
extern const char g2_setup_css[] asm("_binary_g2_setup_css_start");
extern const char g2_setup_js[] asm("_binary_g2_setup_js_start");

typedef struct {
    const char *type;
    const char *body;
} setup_asset_t;

static const setup_asset_t PAGE = { "text/html; charset=utf-8", g2_setup_html };
static const setup_asset_t STYLE = { "text/css; charset=utf-8", g2_setup_css };
static const setup_asset_t SCRIPT = { "text/javascript; charset=utf-8", g2_setup_js };

static esp_err_t send_reply(httpd_req_t *req, const char *status, const char *type, const char *body)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; "
                       "frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t reject(httpd_req_t *req, const char *status, const char *code)
{
    char body[64];
    snprintf(body, sizeof(body), "{\"error\":{\"code\":\"%s\"}}", code);
    const esp_err_t sent = send_reply(req, status, "application/json", body);
    // 未読の POST 本文を破棄するため、拒否した要求では接続を閉じる。
    return req->method == HTTP_POST ? ESP_FAIL : sent;
}

static bool header_is(httpd_req_t *req, const char *name, const char *expected)
{
    char value[64];
    return httpd_req_get_hdr_value_str(req, name, value, sizeof(value)) == ESP_OK &&
           strcmp(value, expected) == 0;
}

static bool local_request(httpd_req_t *req)
{
    return strchr(req->uri, '?') == NULL &&
           (header_is(req, "Host", G2_SETUP_HOST) || header_is(req, "Host", G2_SETUP_HOST ":80")) &&
           (req->method != HTTP_POST || header_is(req, "Origin", G2_SETUP_ORIGIN));
}

static bool read_form(httpd_req_t *req, char *body, size_t capacity)
{
    if (!header_is(req, "Content-Type", FORM_TYPE) || req->content_len == 0 ||
        req->content_len >= capacity) {
        return false;
    }
    const int64_t deadline = esp_timer_get_time() + 3000000;
    size_t offset = 0;
    while (offset < req->content_len) {
        const int bytes = httpd_req_recv(req, body + offset, req->content_len - offset);
        if (bytes <= 0 || esp_timer_get_time() >= deadline) {
            return false;
        }
        offset += (size_t)bytes;
    }
    body[offset] = '\0';
    return memchr(body, '\0', offset) == NULL;
}

static int hex_digit(unsigned char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static size_t decode_field(const char *start, const char *end, uint8_t *dest, size_t capacity)
{
    size_t used = 0;
    for (const char *p = start; p < end; ++p) {
        unsigned char c = *p;
        if (c == '%') {
            if (end - p < 3) {
                return 0;
            }
            const int high = hex_digit(p[1]);
            const int low = hex_digit(p[2]);
            if (high < 0 || low < 0) {
                return 0;
            }
            c = (unsigned char)(high * 16 + low);
            p += 2;
        } else if (c == '+') {
            c = ' ';
        }
        if (c < ' ' || c == 0x7f || used == capacity) {
            return 0;
        }
        dest[used++] = c;
    }
    return used;
}

static bool admin_code_matches(const char *encoded, const g2_setup_t *setup)
{
    uint8_t raw[24];
    char normalized[G2_ADMIN_CODE_LEN];
    const size_t length = decode_field(encoded, encoded + strlen(encoded), raw, sizeof(raw));
    size_t used = 0;
    for (size_t i = 0; i < length; ++i) {
        char c = raw[i];
        if (c == '-' || c == ' ') {
            continue;
        }
        if (used == sizeof(normalized)) {
            used = 0;
            break;
        }
        if (c >= 'a' && c <= 'z') {
            c -= 'a' - 'A';
        }
        if (c == 'O') {
            c = '0';
        } else if (c == 'I' || c == 'L') {
            c = '1';
        }
        normalized[used++] = c;
    }
    const bool valid = used == sizeof(normalized) &&
                       mbedtls_ct_memcmp(normalized, setup->admin_code, sizeof(normalized)) == 0;
    mbedtls_platform_zeroize(raw, sizeof(raw));
    mbedtls_platform_zeroize(normalized, sizeof(normalized));
    return valid;
}

static bool parse_wifi_form(const char *body, wifi_config_t *config)
{
    static const char ssid_key[] = "ssid=";
    static const char password_key[] = "&password=";
    const char *separator = strchr(body, '&');
    if (strncmp(body, ssid_key, sizeof(ssid_key) - 1) != 0 || separator == NULL ||
        strncmp(separator, password_key, sizeof(password_key) - 1) != 0) {
        return false;
    }
    const char *ssid = body + sizeof(ssid_key) - 1;
    const char *password = separator + sizeof(password_key) - 1;
    if (strchr(password, '&') != NULL ||
        decode_field(ssid, separator, config->sta.ssid, sizeof(config->sta.ssid)) == 0) {
        return false;
    }
    const size_t length = decode_field(password, password + strlen(password), config->sta.password,
                                       sizeof(config->sta.password));
    return g0_wifi_password_valid(config->sta.password, length);
}

static void make_token(char token[G2_TOKEN_LEN + 1])
{
    static const char hex[] = "0123456789abcdef";
    uint8_t entropy[G2_TOKEN_LEN / 2];
    esp_fill_random(entropy, sizeof(entropy));
    for (size_t i = 0; i < sizeof(entropy); ++i) {
        token[2 * i] = hex[entropy[i] >> 4];
        token[2 * i + 1] = hex[entropy[i] & 0xf];
    }
    token[G2_TOKEN_LEN] = '\0';
    mbedtls_platform_zeroize(entropy, sizeof(entropy));
}

static bool session_valid(httpd_req_t *req, const g2_setup_t *setup, uint32_t now)
{
    if (!setup->session_id[0] || now - setup->session_started_at >= G2_AP_MAX_S ||
        now - atomic_load(&setup->last_action) >= SESSION_IDLE_S) {
        return false;
    }
    char cookies[192];
    if (httpd_req_get_hdr_value_str(req, "Cookie", cookies, sizeof(cookies)) != ESP_OK) {
        return false;
    }

    static const char prefix[] = SESSION_COOKIE "=";
    bool valid = false;
    char *rest = NULL;
    for (char *cookie = strtok_r(cookies, ";", &rest); cookie; cookie = strtok_r(NULL, ";", &rest)) {
        cookie += strspn(cookie, " \t");
        if (strncmp(cookie, prefix, sizeof(prefix) - 1) == 0) {
            const char *value = cookie + sizeof(prefix) - 1;
            valid = strlen(value) == G2_TOKEN_LEN &&
                    mbedtls_ct_memcmp(value, setup->session_id, G2_TOKEN_LEN) == 0;
            break;
        }
    }
    mbedtls_platform_zeroize(cookies, sizeof(cookies));
    return valid;
}

static esp_err_t send_status(httpd_req_t *req, const g2_setup_t *setup)
{
    static const char *const states[] = {
        [G2_SETUP_READY] = "ready",
        [G2_SETUP_CONNECT_FAILED] = "connect_failed",
        [G2_SETUP_SAVE_FAILED] = "save_failed",
        [G2_SETUP_SAVED] = "saved",
    };
    const char *state = atomic_load(&setup->submitted) ? "testing" : states[setup->result];
    char body[128];
    snprintf(body, sizeof(body), "{\"state\":\"%s\",\"csrf\":\"%s\",\"remaining_s\":%" PRIu32 "}",
             state, setup->csrf, g2_setup_remaining(setup, g2_setup_now()));
    return send_reply(req, "200 OK", "application/json", body);
}

static esp_err_t asset_handler(httpd_req_t *req)
{
    if (!local_request(req)) {
        return reject(req, "403 Forbidden", "CSRF_REJECTED");
    }
    const setup_asset_t *asset = req->user_ctx;
    return send_reply(req, "200 OK", asset->type, asset->body);
}

static esp_err_t login_handler(httpd_req_t *req)
{
    g2_setup_t *setup = req->user_ctx;
    const uint32_t now = g2_setup_now();
    if (!local_request(req)) {
        return reject(req, "403 Forbidden", "CSRF_REJECTED");
    }
    if (!g2_setup_remaining(setup, now)) {
        return reject(req, "410 Gone", "SETUP_EXPIRED");
    }
    if (now < setup->auth_retry_at) {
        return reject(req, "429 Too Many Requests", "RATE_LIMITED");
    }
    static const char prefix[] = "code=";
    char body[sizeof(prefix) + 24 * 3];
    const bool valid = read_form(req, body, sizeof(body)) &&
                       strncmp(body, prefix, sizeof(prefix) - 1) == 0 &&
                       admin_code_matches(body + sizeof(prefix) - 1, setup);
    mbedtls_platform_zeroize(body, sizeof(body));
    if (!valid) {
        if (++setup->failed_logins >= LOGIN_ATTEMPT_LIMIT) {
            setup->failed_logins = 0;
            setup->auth_retry_at = now + LOGIN_RETRY_S;
        }
        return reject(req, "401 Unauthorized", "AUTH_REQUIRED");
    }

    make_token(setup->session_id);
    make_token(setup->csrf);
    setup->failed_logins = 0;
    setup->session_started_at = g2_setup_now();
    atomic_store(&setup->last_action, setup->session_started_at);

    char cookie[96];
    snprintf(cookie, sizeof(cookie), SESSION_COOKIE "=%s; Path=/; HttpOnly; SameSite=Strict",
             setup->session_id);
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    return send_status(req, setup);
}

static esp_err_t status_handler(httpd_req_t *req)
{
    const g2_setup_t *setup = req->user_ctx;
    const uint32_t now = g2_setup_now();
    if (!local_request(req)) {
        return reject(req, "403 Forbidden", "CSRF_REJECTED");
    }
    if (!g2_setup_remaining(setup, now)) {
        return reject(req, "410 Gone", "SETUP_EXPIRED");
    }
    if (!session_valid(req, setup, now)) {
        return reject(req, "401 Unauthorized", "AUTH_REQUIRED");
    }
    return send_status(req, setup);
}

static esp_err_t test_handler(httpd_req_t *req)
{
    g2_setup_t *setup = req->user_ctx;
    const uint32_t now = g2_setup_now();
    if (!local_request(req)) {
        return reject(req, "403 Forbidden", "CSRF_REJECTED");
    }
    if (!g2_setup_remaining(setup, now)) {
        return reject(req, "410 Gone", "SETUP_EXPIRED");
    }
    if (!session_valid(req, setup, now)) {
        return reject(req, "401 Unauthorized", "AUTH_REQUIRED");
    }
    if (!header_is(req, "X-CSRF-Token", setup->csrf)) {
        return reject(req, "403 Forbidden", "CSRF_REJECTED");
    }
    if (atomic_load(&setup->submitted) || setup->result == G2_SETUP_SAVED) {
        return reject(req, "409 Conflict", "OPERATION_BUSY");
    }

    char body[sizeof("ssid=&password=") + 3 * (32 + 64)];
    const bool valid = read_form(req, body, sizeof(body)) && parse_wifi_form(body, &setup->candidate);
    mbedtls_platform_zeroize(body, sizeof(body));
    if (!valid) {
        mbedtls_platform_zeroize(&setup->candidate, sizeof(setup->candidate));
        return reject(req, "422 Unprocessable Content", "INVALID_CONFIG");
    }
    atomic_store(&setup->last_action, g2_setup_now());
    const esp_err_t sent = send_reply(req, "202 Accepted", "application/json", "{\"state\":\"testing\"}");
    atomic_store(&setup->submitted, true);
    return sent;
}

esp_err_t g2_setup_http_start(httpd_handle_t *server, g2_setup_t *setup)
{
    wifi_mode_t mode;
    esp_err_t err = esp_wifi_get_mode(&mode);
    if (err != ESP_OK) {
        return err;
    }
    if (mode != WIFI_MODE_AP) {
        return ESP_ERR_INVALID_STATE;
    }
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 5632;
    config.max_open_sockets = 4;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 2;
    config.send_wait_timeout = 2;

    httpd_handle_t handle;
    err = httpd_start(&handle, &config);
    if (err != ESP_OK) {
        return err;
    }
    const httpd_uri_t routes[] = {
        { .uri = "/", .method = HTTP_GET, .handler = asset_handler, .user_ctx = (void *)&PAGE },
        { .uri = "/setup.css", .method = HTTP_GET, .handler = asset_handler, .user_ctx = (void *)&STYLE },
        { .uri = "/setup.js", .method = HTTP_GET, .handler = asset_handler, .user_ctx = (void *)&SCRIPT },
        { .uri = "/api/session", .method = HTTP_POST, .handler = login_handler, .user_ctx = setup },
        { .uri = "/api/wifi/status", .method = HTTP_GET, .handler = status_handler, .user_ctx = setup },
        { .uri = "/api/wifi/test", .method = HTTP_POST, .handler = test_handler, .user_ctx = setup },
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) {
        err = httpd_register_uri_handler(handle, &routes[i]);
        if (err != ESP_OK) {
            httpd_stop(handle);
            return err;
        }
    }
    *server = handle;
    return ESP_OK;
}
