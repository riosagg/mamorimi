/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "telegram_api.h"

#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_http_client.h"
#include "mbedtls/platform_util.h"
#include "sdkconfig.h"
#include "telegram_settings.h"

enum { RESPONSE_MAX = 20 * 1024, HTTP_TIMEOUT_MS = 6000, POLL_SLICE_MS = 250 };
static const char *TAG = "telegram_api";

typedef struct {
    char *text;
    size_t length;
    bool failed, quoted, escaped;
    bool polling, interrupted, uploading;
    int64_t poll_deadline_us;
    int depth;
    unsigned key_length, number_state;
    char key[10];
    int64_t number, update_id;
} response_t;

static int64_t last_update;
static unsigned retry_after;
int64_t telegram_last_update(void) { return last_update; }
unsigned telegram_retry_after(void) { return retry_after; }

// Read only top-level update IDs while discarding an oversized update body.
static void scan_update_id(response_t *state, const char *data, size_t size)
{
    for (size_t i = 0; i < size; ++i) {
        unsigned char ch = data[i];
        if (state->quoted) {
            if (state->escaped) { state->escaped = false; state->key_length = 10; }
            else if (ch == '\\') state->escaped = true;
            else if (ch == '"') {
                state->quoted = false;
                if (state->depth == 3 && state->key_length == 9 && !memcmp(state->key, "update_id", 9))
                    state->number_state = 1;
            } else if (state->key_length < sizeof(state->key)) state->key[state->key_length++] = ch;
            continue;
        }
        if (state->number_state && ch != ' ' && ch != '\r' && ch != '\n' && ch != '\t') {
            if (state->number_state == 1 && ch == ':') {
                state->number_state = 2;
                state->number = 0;
            } else if (state->number_state >= 2 && ch >= '0' && ch <= '9'
                       && state->number <= INT64_C(450359962737049)) {
                state->number = state->number * 10 + ch - '0';
                state->number_state = 3;
            } else {
                if (state->number_state == 3 && (ch == ',' || ch == '}') && state->number > state->update_id)
                    state->update_id = state->number;
                state->number_state = 0;
            }
        }
        if (ch == '"') { state->quoted = true; state->key_length = 0; }
        else if (ch == '{' || ch == '[') ++state->depth;
        else if (ch == '}' || ch == ']') --state->depth;
    }
}

static esp_err_t collect_response(esp_http_client_event_t *event)
{
    response_t *response = event->user_data;
    if (response && response->polling) {
        if (event->event_id == HTTP_EVENT_HEADERS_SENT) {
            // Keep the normal connection/TLS timeout. The long wait starts after the handshake.
            response->poll_deadline_us = esp_timer_get_time() + (TG_POLL_SECONDS + 4) * INT64_C(1000000);
            esp_http_client_set_timeout_ms(event->client, POLL_SLICE_MS);
        } else if (event->event_id == HTTP_EVENT_ON_HEADER) {
            // Finish an arriving update, then use the normal timeout for any reply on this socket.
            response->polling = false;
            esp_http_client_set_timeout_ms(event->client, HTTP_TIMEOUT_MS);
        }
    }
    if (event->event_id != HTTP_EVENT_ON_DATA || event->data_len <= 0 || !response) {
        return ESP_OK;
    }
    scan_update_id(response, event->data, event->data_len);
    if (response->failed) return ESP_OK;
    size_t length = response->length + event->data_len;
    char *text = length <= (response->uploading ? 4096 : RESPONSE_MAX) ? realloc(response->text, length + 1) : NULL;
    if (!text) {
        response->failed = true;
        return ESP_OK;
    }
    memcpy(text + response->length, event->data, event->data_len);
    text[length] = '\0';
    response->text = text;
    response->length = length;
    return ESP_OK;
}

// The Telegram worker issues its requests back to back (getUpdates ->
// answerCallbackQuery -> sendMessage). One HTTP client is reused for at most
// TELEGRAM_REUSED_REQUESTS of them and is then closed, so the socket, the TLS
// state and the client buffers are released between poll cycles instead of
// being kept for the whole life of the device.
//
// Before every request the path, the body pointer and the response buffers are
// reset and the event handler points at the response of that request only. A
// short or failed body, a Bot token change, or an oversized reply closes the
// client, so the next request never travels over a connection in an unknown
// state or with another Bot's credentials.
#if CONFIG_CSI_LIVE_TELEGRAM_REUSE
enum { TELEGRAM_REUSE_ENABLED = 1 };
#else
enum { TELEGRAM_REUSE_ENABLED = 0 };
#endif
enum { TELEGRAM_REUSED_REQUESTS = 4 };

typedef struct {
    esp_http_client_handle_t client;
    char token[TG_TOKEN_SIZE];
    unsigned requests;
} reuse_t;

static reuse_t reuse;
static struct { atomic_uint attempts, reused, discarded, last_ms; } statistics;

void telegram_reuse_stats(telegram_reuse_t *output)
{
    if (output) *output = (telegram_reuse_t){statistics.attempts, statistics.reused,
                                          statistics.discarded, statistics.last_ms};
}

static void reuse_close(void)
{
    if (reuse.client) {
        esp_http_client_cleanup(reuse.client);
        reuse.client = NULL;
    }
    mbedtls_platform_zeroize(reuse.token, sizeof(reuse.token));
    reuse.requests = 0;
}

void telegram_reuse_end_cycle(void)
{
    reuse_close();
}

void telegram_reuse_reset(void)
{
    reuse_close();
    atomic_store(&statistics.attempts, 0);
    atomic_store(&statistics.reused, 0);
    atomic_store(&statistics.discarded, 0);
    atomic_store(&statistics.last_ms, 0);
}

static esp_err_t perform_request(esp_http_client_handle_t client, response_t *response)
{
    if (!response->polling) return esp_http_client_perform(client);

    // IDF 5.5.7 logs each timed header read as a warning. This is the only
    // HTTP client in the application. Keep errors visible and restore its level.
    esp_log_level_t level = esp_log_level_get("HTTP_CLIENT");
    if (level > ESP_LOG_ERROR) esp_log_level_set("HTTP_CLIENT", ESP_LOG_ERROR);
    esp_err_t result;
    do {
        // On EAGAIN in fetch_headers, perform resumes the same request without
        // sending another POST. Only this worker may close or reuse the TLS client.
        result = esp_http_client_perform(client);
        if (result != ESP_ERR_HTTP_EAGAIN || !response->polling || !response->poll_deadline_us) break;
        if (telegram_poll_interrupted()) {
            response->interrupted = true;
            break;
        }
    } while (esp_timer_get_time() < response->poll_deadline_us);
    if (level > ESP_LOG_ERROR) esp_log_level_set("HTTP_CLIENT", level);
    esp_http_client_set_timeout_ms(client, HTTP_TIMEOUT_MS);
    return result;
}

// The CSV contains only numbers, timestamps and the fixed header. Neither it
// nor our localized captions can contain this multipart delimiter.
#define CSV_BOUNDARY "----mamorimi-debug-csv"
typedef struct {
    esp_http_client_handle_t client;
    int64_t deadline;
    size_t left;
} upload_t;

static bool write_upload(void *sink, const char *data, size_t size)
{
    upload_t *upload = sink;
    if (size > upload->left) return false;
    while (size) {
        if (telegram_poll_interrupted() || esp_timer_get_time() >= upload->deadline) return false;
        int n = esp_http_client_write(upload->client, data, (int)size);
        if (n <= 0 || (size_t)n > size) return false;
        data += n;
        size -= n;
        upload->left -= n;
    }
    return true;
}

static esp_err_t post_document(esp_http_client_handle_t client, const char *chat,
                               const telegram_document_t *file, response_t *response)
{
    static const char end[] = "\r\n--" CSV_BOUNDARY "--\r\n";
    char fields[640];
    int n = snprintf(fields, sizeof(fields),
        "--" CSV_BOUNDARY "\r\nContent-Disposition: form-data; name=\"chat_id\"\r\n\r\n%s\r\n"
        "--" CSV_BOUNDARY "\r\nContent-Disposition: form-data; name=\"caption\"\r\n\r\n%s\r\n"
        "--" CSV_BOUNDARY "\r\nContent-Disposition: form-data; name=\"document\"; filename=\"%s\"\r\n"
        "Content-Type: text/csv; charset=utf-8\r\n\r\n", chat, file->caption, file->filename);
    if (n <= 0 || n >= (int)sizeof(fields) || file->size > INT_MAX - n - sizeof(end)) return ESP_FAIL;
    upload_t upload = {client, esp_timer_get_time() + INT64_C(20000000), n + file->size + sizeof(end) - 1};
    if (esp_http_client_set_header(client, "Content-Type", "multipart/form-data; boundary=" CSV_BOUNDARY) != ESP_OK ||
        esp_http_client_open(client, (int)upload.left) != ESP_OK ||
        !write_upload(&upload, fields, n) || !file->stream(file->context, write_upload, &upload) ||
        upload.left != sizeof(end) - 1 || !write_upload(&upload, end, sizeof(end) - 1) ||
        esp_http_client_fetch_headers(client) < 0) return ESP_FAIL;

    // HTTP_EVENT_ON_DATA collects the body, including data read with the headers.
    while (!esp_http_client_is_complete_data_received(client)) {
        if (response->failed || telegram_poll_interrupted() || esp_timer_get_time() >= upload.deadline)
            return ESP_FAIL;
        int count = esp_http_client_read(client, fields, sizeof(fields));
        // Reading just the final HTTP chunk can complete the response with zero payload.
        if (count < 0 || (!count && !esp_http_client_is_complete_data_received(client))) return ESP_FAIL;
    }
    return ESP_OK;
}

static const char *call_api(const char *token, const char *method, const char *body, cJSON **output, bool polling,
                            const telegram_document_t *document)
{
    retry_after = 0;
    last_update = 0;
    if (polling && telegram_poll_interrupted()) return "interrupted";
    char path[TG_TOKEN_SIZE + 32];
    char url[sizeof(path) + 32];
    snprintf(path, sizeof(path), "/bot%s/%s", token, method);
    snprintf(url, sizeof(url), "https://api.telegram.org%s", path);
    response_t response = {.polling = polling, .uploading = document != NULL};
    const char *error = "network";
    ++statistics.attempts;
    int64_t request_started = esp_timer_get_time();
    statistics.last_ms = 0;
    // A different Bot token must never use the previous Bot's connection, and
    // an old connection is not kept beyond the per-cycle request budget.
    // The streaming API owns a fresh handle. Never keep two TLS connections open.
    if (reuse.client && (document || strcmp(reuse.token, token) || reuse.requests >= TELEGRAM_REUSED_REQUESTS))
        reuse_close();
#if CONFIG_CSI_LIVE_TELEGRAM_REUSE
    bool reused = reuse.client != NULL;
#else
    bool reused = false;
#endif
    esp_http_client_config_t config = {
        .host = "api.telegram.org",
        .path = path,
        .transport_type = HTTP_TRANSPORT_OVER_SSL,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .method = HTTP_METHOD_POST,
        .disable_auto_redirect = true,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
        .event_handler = collect_response,
        .user_data = &response,
    };
    esp_http_client_handle_t client = reuse.client;
    if (reused && esp_http_client_set_url(client, url) != ESP_OK) {
        // The reused handle cannot address the new method: start from a new one.
        reuse_close();
        reused = false;
        client = NULL;
        ++statistics.discarded;
    }
    if (!client) {
        client = esp_http_client_init(&config);
        if (!client) {
            free(response.text);
            ++statistics.discarded;
            mbedtls_platform_zeroize(path, sizeof(path));
            mbedtls_platform_zeroize(url, sizeof(url));
            return error;
        }
        reuse.client = client;
        reuse.requests = 0;
        snprintf(reuse.token, sizeof(reuse.token), "%s", token);
    } else {
        ++statistics.reused;
    }
    ++reuse.requests;
    bool clean = false;
    int status_code = 0;
    bool done = false;
    if (esp_http_client_set_user_data(client, &response) == ESP_OK) {
        if (document) done = post_document(client, body, document, &response) == ESP_OK;
        else done = esp_http_client_set_header(client, "Content-Type", "application/json") == ESP_OK
            && esp_http_client_set_post_field(client, body, strlen(body)) == ESP_OK
            && perform_request(client, &response) == ESP_OK;
    }
    if (done) {
        int status = status_code = esp_http_client_get_status_code(client);
        bool complete = esp_http_client_is_complete_data_received(client);
        if (status == 200) last_update = response.update_id;
        if (status == 200 && complete && !response.failed && response.text) {
            cJSON *root = cJSON_Parse(response.text);
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "ok"))) {
                *output = cJSON_DetachItemFromObjectCaseSensitive(root, "result");
            }
            cJSON_Delete(root);
            error = *output ? NULL : "response";
        } else if (status == 401 || status == 404) {
            error = "token";
        } else if (status == 409) {
            error = "conflict";
        } else if (status == 429) {
            error = "rate";
            cJSON *root = response.text ? cJSON_Parse(response.text) : NULL;
            cJSON *value = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "parameters"), "retry_after");
            if (cJSON_IsNumber(value) && value->valuedouble > 0 && value->valuedouble <= 86400)
                retry_after = (unsigned)value->valuedouble;
            cJSON_Delete(root);
        } else if (status == 400 || status == 403) {
            error = "telegram";
        } else if (response.failed) {
            error = last_update > 0 ? "skipped" : "response";
        } else if (status == 200) {
            error = "response";
        }
        // Reuse only after the whole body has been consumed. A truncated or
        // oversized body leaves the socket unusable for the next request.
        clean = !error && !response.failed && complete;
    } else if (response.interrupted) {
        error = "interrupted";
    }
    // Method name, duration and whether the connection was shared only: the
    // path (which contains the Bot token) is never logged.
    statistics.last_ms = (unsigned)((esp_timer_get_time() - request_started) / 1000);
    ESP_LOGI(TAG, "Telegram request %s reuse=%s elapsed_ms=%u status=%d result=%s",
             method, reused ? "yes" : "no", statistics.last_ms, status_code, error ? error : "ok");
    // ESP-IDF keeps these pointers without copying them. Neither may outlive
    // this call, even while the HTTP client survives until the end of a cycle.
    // NULL also deletes Content-Type in IDF 5.5.7. Use a static empty body
    // to detach the old pointer without changing headers on a reused client.
    if (esp_http_client_set_user_data(client, NULL) != ESP_OK
        || esp_http_client_set_post_field(client, "", 0) != ESP_OK) clean = false;
    // Keep the connection only when the whole body was read. Any other outcome
    // (network error, truncated or oversized body, reuse disabled at build
    // time) closes it so the next request starts from a known state.
    if (document || !clean || !TELEGRAM_REUSE_ENABLED) {
        esp_http_client_close(client);
        ++statistics.discarded;
        reuse_close();
    }
    free(response.text);
    mbedtls_platform_zeroize(path, sizeof(path));
    mbedtls_platform_zeroize(url, sizeof(url));
    return error;
}

const char *telegram_send_document(const telegram_destination_t *destination, const telegram_document_t *file)
{
    cJSON *result = NULL;
    const char *error = call_api(destination->token, "sendDocument", destination->chat, &result, false, file);
    const cJSON *document = cJSON_GetObjectItemCaseSensitive(result, "document");
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(document, "file_id"));
    if (!error && (!id || !*id)) error = "response";
    cJSON_Delete(result);
    return error;
}

const char *telegram_call(const char *token, const char *method, const char *body, cJSON **output)
{
    return call_api(token, method, body, output, false, NULL);
}

const char *telegram_poll_updates(const char *token, const char *body, cJSON **output)
{
    return call_api(token, "getUpdates", body, output, true, NULL);
}

static bool bot_username(const char *text)
{
    const char allowed[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_";
    return text && text[0] && strlen(text) < TG_BOT_SIZE && strspn(text, allowed) == strlen(text);
}

const char *telegram_verify_bot(telegram_destination_t *destination)
{
    cJSON *result = NULL;
    const char *error = telegram_call(destination->token, "getMe", "{}", &result);
    if (error) {
        return error;
    }
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(result, "username"));
    bool valid = bot_username(name) && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result, "is_bot"));
    if (valid) {
        snprintf(destination->bot, sizeof(destination->bot), "%s", name);
    }
    cJSON_Delete(result);
    if (!valid) {
        return "response";
    }

    result = NULL;
    error = telegram_call(destination->token, "getWebhookInfo", "{}", &result);
    if (!error) {
        const char *url = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(result, "url"));
        error = !url ? "response" : url[0] ? "webhook" : NULL;
    }
    cJSON_Delete(result);
    return error;
}

int64_t telegram_id(const cJSON *object, const char *field)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, field);
    const double maximum = 4503599627370495.0; // Telegram IDs use at most 52 significant bits.
    if (!cJSON_IsNumber(item) || !(item->valuedouble >= -maximum && item->valuedouble <= maximum)) {
        return 0;
    }
    int64_t value = (int64_t)item->valuedouble;
    return (double)value == item->valuedouble ? value : 0;
}

static bool match_message(const cJSON *message, telegram_destination_t *destination, const char *nonce)
{
    const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "text"));
    const cJSON *chat = cJSON_GetObjectItemCaseSensitive(message, "chat");
    const cJSON *from = cJSON_GetObjectItemCaseSensitive(message, "from");
    const char *kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(chat, "type"));
    int64_t user_id = telegram_id(from, "id");
    int64_t chat_id = telegram_id(chat, "id");
    if (!text || !kind || user_id <= 0 || !chat_id
        || !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(from, "is_bot"))
        || cJSON_GetObjectItemCaseSensitive(message, "sender_chat")) {
        return false;
    }
    char command[TG_BOT_SIZE + TG_NONCE_SIZE + 10];
    if (!strcmp(kind, "private") && chat_id == user_id) {
        snprintf(command, sizeof(command), "/start %s", nonce);
        kind = "private";
    } else if ((!strcmp(kind, "group") || !strcmp(kind, "supergroup")) && chat_id < 0) {
        snprintf(command, sizeof(command), "/start@%s %s", destination->bot, nonce);
        kind = "group";
    } else {
        return false;
    }
    if (strcmp(text, command)) {
        // Some Telegram clients deliver an unqualified /start for a group deep link.
        snprintf(command, sizeof(command), "/start %s", nonce);
        if (strcmp(text, command)) {
            return false;
        }
    }
    snprintf(destination->chat, sizeof(destination->chat), "%" PRId64, chat_id);
    snprintf(destination->user, sizeof(destination->user), "%" PRId64, user_id);
    snprintf(destination->kind, sizeof(destination->kind), "%s", kind);
    return true;
}

const char *telegram_find_chat(telegram_destination_t *destination, const char *nonce, int64_t *offset)
{
    // A button press can skip a small backlog without polling during normal measurement.
    for (int attempt = 0; attempt < 4; ++attempt) {
        char body[112];
        snprintf(body, sizeof(body),
                 "{\"offset\":%" PRId64 ",\"limit\":1,\"timeout\":1,\"allowed_updates\":[\"message\"]}", *offset);
        cJSON *result = NULL;
        const char *error = telegram_call(destination->token, "getUpdates", body, &result);
        if (error) {
            if (!strcmp(error, "skipped") && telegram_last_update() >= *offset) {
                *offset = telegram_last_update() + 1;
                continue;
            }
            return error;
        }
        bool valid = cJSON_IsArray(result);
        const cJSON *update = cJSON_GetArrayItem(result, 0);
        bool has_update = update != NULL;
        int64_t id = telegram_id(update, "update_id");
        bool found = id >= *offset && id > 0
            && match_message(cJSON_GetObjectItemCaseSensitive(update, "message"), destination, nonce);
        cJSON_Delete(result);
        if (!valid || (has_update && (id < *offset || id <= 0))) {
            return "response";
        }
        if (!id) {
            return "waiting";
        }
        *offset = id + 1;
        if (found) {
            return NULL;
        }
    }
    return "waiting";
}

const char *telegram_send_text(const telegram_destination_t *destination, const char *text)
{
    return telegram_send_message(destination, text, NULL, 0, NULL, NULL);
}

static unsigned utf16_units(const char *utf8)
{
    unsigned units = 0;
    for (const unsigned char *p = (const unsigned char *)utf8; *p; ++p)
        if ((*p & 0xc0) != 0x80) units += *p >= 0xf0 ? 2 : 1;
    return units;
}

const char *telegram_send_message(const telegram_destination_t *destination, const char *text,
                                  const char *markup, int64_t reply_to, const telegram_mention_t *mention,
                                  int64_t *message_id)
{
    cJSON *message = cJSON_CreateObject();
    char *body = NULL;
    // Send the decimal chat ID without truncating it to 32 bits.
    if (message && cJSON_AddRawToObject(message, "chat_id", destination->chat)
        && cJSON_AddStringToObject(message, "text", text)) {
        if (markup && !cJSON_AddRawToObject(message, "reply_markup", markup)) {
            cJSON_Delete(message);
            return "unavailable";
        }
        if (mention && mention->user > 0) {
            cJSON *entities = cJSON_AddArrayToObject(message, "entities");
            cJSON *entity = cJSON_CreateObject();
            if (!entities || !entity) {
                cJSON_Delete(entity);
                cJSON_Delete(message);
                return "unavailable";
            }
            cJSON_AddItemToArray(entities, entity);
            cJSON *user = cJSON_AddObjectToObject(entity, "user");
            if (!user || !cJSON_AddStringToObject(entity, "type", "text_mention")
                || !cJSON_AddNumberToObject(entity, "offset", 0)
                || !cJSON_AddNumberToObject(entity, "length", utf16_units(mention->label))
                || !cJSON_AddNumberToObject(user, "id", (double)mention->user)
                || !cJSON_AddBoolToObject(user, "is_bot", false)
                || !cJSON_AddStringToObject(user, "first_name", mention->label)) {
                cJSON_Delete(message);
                return "unavailable";
            }
        }
        if (reply_to > 0) {
            cJSON *reply = cJSON_AddObjectToObject(message, "reply_parameters");
            if (!reply || !cJSON_AddNumberToObject(reply, "message_id", (double)reply_to)
                || !cJSON_AddBoolToObject(reply, "allow_sending_without_reply", true)) {
                cJSON_Delete(message);
                return "unavailable";
            }
        }
        body = cJSON_PrintUnformatted(message);
    }
    cJSON_Delete(message);
    if (!body) {
        return "unavailable";
    }
    cJSON *result = NULL;
    const char *error = telegram_call(destination->token, "sendMessage", body, &result);
    cJSON_free(body);
    if (!error && !cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(result, "message_id"))) {
        error = "response";
    }
    if (!error && message_id) *message_id = telegram_id(result, "message_id");
    cJSON_Delete(result);
    return error;
}

const char *telegram_send_test(const telegram_destination_t *destination)
{
    return telegram_send_text(destination, telegram_text(telegram_settings_language(), TG_TEXT_TEST_NOTICE));
}
