/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "setup_network_state.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"
#include "mbedtls/platform_util.h"

static bool token_valid(const char *token)
{
    if (!token || strnlen(token, 33) != 32) return false;
    for (unsigned i = 0; i < 32; ++i)
        if (!((token[i] >= '0' && token[i] <= '9') || (token[i] >= 'a' && token[i] <= 'f'))) return false;
    return true;
}
static bool token_equal(const char *a, const char *b)
{
    if (!token_valid(a) || !token_valid(b)) return false;
    unsigned difference = 0;
    for (unsigned i = 0; i < 32; ++i) difference |= (unsigned char)a[i] ^ (unsigned char)b[i];
    return difference == 0;
}
void setup_state_init(setup_network_state_t *state, int64_t now, bool initial, const char *cookie, const char *csrf)
{
    *state = (setup_network_state_t){.opened=now,.activity=now,.initial=initial,.revision=1};
    memcpy(state->cookie, cookie, 33); memcpy(state->csrf, csrf, 33);
}
unsigned setup_state_remaining(const setup_network_state_t *state, int64_t now)
{
    if (!state->cookie[0]) return 0;
    int64_t idle = state->activity + (state->initial ? 900 : 600);
    int64_t hard = state->opened + SETUP_MAX_SECONDS;
    int64_t end = idle < hard ? idle : hard;
    return state->phase == SETUP_EXPIRED || now >= end ? 0 : (unsigned)(end - now);
}
void setup_state_activity(setup_network_state_t *state, int64_t now)
{
    if (setup_state_remaining(state, now)) state->activity = now;
}
static void stop_candidate(setup_network_state_t *state)
{
    mbedtls_platform_zeroize(state->candidate.password, sizeof(state->candidate.password));
    state->ip = 0; state->start_pending = false; state->stop_pending = true;
}
void setup_state_tick(setup_network_state_t *state, int64_t now, bool associated)
{
    if (state->committed) return;
    if (!setup_state_remaining(state, now)) {
        state->phase = SETUP_EXPIRED; stop_candidate(state);
    } else if (state->phase == SETUP_CONNECTING && now >= state->deadline) {
        setup_state_failed(state, state->revision, associated ? SETUP_REASON_DHCP : SETUP_REASON_TIMEOUT);
    }
}
bool setup_state_session(const setup_network_state_t *state, const char *cookies, const char *csrf, bool write, int64_t now)
{
    if (!cookies || (write && (!setup_state_remaining(state, now) || !token_equal(state->csrf, csrf)))) return false;
    static const char name[] = "mimamori_setup=";
    while (*cookies) {
        cookies += strspn(cookies, "; "); size_t length = strcspn(cookies, ";");
        if (length == sizeof(name) - 1 + 32 && !strncmp(cookies, name, sizeof(name) - 1)) {
            char token[33]; memcpy(token, cookies + sizeof(name) - 1, 32); token[32] = 0;
            if (token_equal(state->cookie, token)) return true;
        }
        cookies += length;
    }
    return false;
}
esp_err_t setup_state_start(setup_network_state_t *state, const wifi_credentials_t *value, bool saved,
                             const char *id, int64_t now)
{
    if (!wifi_credentials_valid(value) || !token_valid(id)) return ESP_ERR_INVALID_ARG;
    if (!setup_state_remaining(state, now) || state->phase == SETUP_CONNECTING || state->committed)
        return ESP_ERR_INVALID_STATE;
    mbedtls_platform_zeroize(&state->candidate, sizeof(state->candidate));
    state->candidate = *value; memcpy(state->operation, id, 33);
    if (!++state->revision) state->revision = 1;
    state->phase = SETUP_CONNECTING; state->reason = SETUP_REASON_NONE; state->ip = 0;
    state->using_saved = saved; state->deadline = now + SETUP_CONNECT_SECONDS;
    state->start_pending = true; state->stop_pending = false;
    setup_state_activity(state, now);
    return ESP_OK;
}
void setup_state_ready(setup_network_state_t *state, uint32_t revision, uint32_t ip)
{
    if ((state->phase == SETUP_CONNECTING || state->phase == SETUP_READY) && !state->committed && state->revision == revision && ip) {
        state->phase = SETUP_READY; state->ip = ip;
    }
}
void setup_state_failed(setup_network_state_t *state, uint32_t revision, setup_reason_t reason)
{
    if (!state->committed && state->revision == revision &&
        (state->phase == SETUP_CONNECTING || state->phase == SETUP_READY)) {
        state->phase = SETUP_FAILED; state->reason = reason; stop_candidate(state);
    }
}
esp_err_t setup_state_cancel(setup_network_state_t *state, const char *id, int64_t now)
{
    if (!token_equal(state->operation, id) || !setup_state_remaining(state, now) || state->committed)
        return ESP_ERR_INVALID_STATE;
    if (state->phase == SETUP_CONNECTING || state->phase == SETUP_READY) {
        state->phase = SETUP_CANCELLED; stop_candidate(state); setup_state_activity(state, now);
    }
    return ESP_OK;
}
bool setup_state_finish(const setup_network_state_t *state, const char *id, uint32_t revision, int64_t now)
{
    return token_equal(state->operation, id) && state->revision == revision && state->phase == SETUP_READY
        && state->ip && (state->committed || setup_state_remaining(state, now) >= SETUP_HANDOFF_SECONDS);
}
void setup_state_committed(setup_network_state_t *state, int64_t now)
{
    unsigned remaining=setup_state_remaining(state,now);
    // Whole-second time is rounded down: three ticks leave at least two seconds.
    state->committed = true; state->switch_after = now + (remaining<SETUP_HANDOFF_SECONDS?remaining:SETUP_HANDOFF_SECONDS);
    mbedtls_platform_zeroize(state->candidate.password, sizeof(state->candidate.password));
}
void setup_state_clear(setup_network_state_t *state) { mbedtls_platform_zeroize(state, sizeof(*state)); }
const char *setup_phase_name(setup_phase_t phase)
{
    static const char *const names[] = {"idle","connecting","ready","failed","cancelled","expired"};
    return names[phase];
}
const char *setup_reason_name(setup_reason_t reason)
{
    static const char *const names[] = {"","authentication","not_found","dhcp","timeout","connection","address","direct"};
    return names[reason];
}
static const uint8_t setup_ipv4[] = {192, 168, 4, 1};
bool setup_ap_address(const uint8_t *address, size_t length)
{
    static const uint8_t mapped[] = {0,0,0,0,0,0,0,0,0,0,255,255};
    return (length == 4 && !memcmp(address, setup_ipv4, 4)) ||
        (length == 16 && !memcmp(address, mapped, 12) && !memcmp(address + 12, setup_ipv4, 4));
}
bool setup_ap_client_address(const uint8_t *address)
{
    return !memcmp(address, setup_ipv4, 3) && address[3] > 1 && address[3] < 255;
}

bool setup_portal_probe_host(const char *host)
{
    // Dedicated Android connectivity checks. Leave other hostnames unresolved.
    return !strcasecmp(host, "connectivitycheck.gstatic.com") ||
           !strcasecmp(host, "connectivitycheck.android.com");
}

size_t setup_portal_dns_reply(uint8_t *packet, size_t length, size_t capacity)
{
    enum { DNS_HEADER_LENGTH = 12, QUESTION_TRAILER_LENGTH = 5, DNS_A = 1, DNS_IN = 1 };
    if (length < DNS_HEADER_LENGTH + QUESTION_TRAILER_LENGTH || length > capacity ||
        (packet[2] & 0xf8) || packet[4] != 0 || packet[5] != 1) return 0;

    char name[254];
    size_t name_length = 0;
    size_t offset = DNS_HEADER_LENGTH;
    while (offset < length && packet[offset]) {
        size_t label_size = packet[offset++];
        if (label_size > 63 || label_size >= length - offset ||
            name_length + label_size + 1 >= sizeof(name) ||
            memchr(packet + offset, 0, label_size) || memchr(packet + offset, '.', label_size)) return 0;
        if (name_length) name[name_length++] = '.';
        memcpy(name + name_length, packet + offset, label_size);
        name_length += label_size;
        offset += label_size;
    }
    if (length - offset < QUESTION_TRAILER_LENGTH || !name_length) return 0;
    name[name_length] = '\0';

    size_t end = offset + QUESTION_TRAILER_LENGTH;
    bool probe = setup_portal_probe_host(name) && packet[offset + 3] == 0 && packet[offset + 4] == DNS_IN;
    bool answer = probe && packet[offset + 1] == 0 && packet[offset + 2] == DNS_A;
    // Return a zero-TTL IPv4 answer for probe hosts. The name points to the question.
    static const uint8_t record_header[] = {0xc0, DNS_HEADER_LENGTH, 0, DNS_A, 0, DNS_IN, 0, 0, 0, 0, 0, 4};
    size_t record_length = sizeof(record_header) + sizeof(setup_ipv4);
    if (answer && capacity - end < record_length) return 0;
    packet[2] = 0x80 | (packet[2] & 1);
    packet[3] = probe ? 0 : 3;
    memset(packet + 6, 0, 6);
    if (answer) {
        packet[7] = 1;
        memcpy(packet + end, record_header, sizeof(record_header));
        memcpy(packet + end + sizeof(record_header), setup_ipv4, sizeof(setup_ipv4));
        end += record_length;
    }
    return end;
}

static int coding_weight(const char *parameter)
{
    if (!parameter) return 1000;
    parameter += strspn(parameter, " \t");
    if (strncasecmp(parameter, "q=", 2) || (parameter[2] != '0' && parameter[2] != '1')) return 0;
    int weight = (parameter[2] - '0') * 1000;
    parameter += 3;
    if (*parameter == '.') {
        ++parameter;
        for (int place = 100; place && *parameter >= '0' && *parameter <= '9'; place /= 10) {
            weight += (*parameter++ - '0') * place;
        }
    }
    return weight <= 1000 && !parameter[strspn(parameter, " \t")] ? weight : 0;
}

setup_encoding_t setup_select_encoding(char *encodings, bool identity_available, bool gzip_available)
{
    if (!encodings) return identity_available ? SETUP_ENCODING_IDENTITY : SETUP_ENCODING_GZIP;
    int gzip = -1, identity = -1, wildcard = -1;
    char *next = NULL;
    for (char *coding = strtok_r(encodings, ",", &next); coding; coding = strtok_r(NULL, ",", &next)) {
        coding += strspn(coding, " \t");
        char *parameter = strchr(coding, ';');
        if (parameter) *parameter++ = '\0';
        size_t size = strlen(coding);
        while (size && (coding[size - 1] == ' ' || coding[size - 1] == '\t')) coding[--size] = '\0';
        int weight = coding_weight(parameter);
        if (!strcasecmp(coding, "gzip") || !strcasecmp(coding, "x-gzip")) gzip = weight;
        else if (!strcasecmp(coding, "identity")) identity = weight;
        else if (!strcmp(coding, "*")) wildcard = weight;
    }
    if (gzip < 0) gzip = wildcard;
    if (gzip_available && gzip > 0 && (!identity_available || gzip >= identity)) return SETUP_ENCODING_GZIP;
    if (identity_available && (identity > 0 || (identity < 0 && wildcard != 0))) return SETUP_ENCODING_IDENTITY;
    return SETUP_ENCODING_UNAVAILABLE;
}

static cJSON *flat_object(const char *body, size_t length)
{
    if (!length || length > 768 || memchr(body, 0, length)) return NULL;
    unsigned depth = 0; bool quoted = false;
    for (size_t i = 0; i < length; ++i) {
        if (quoted && body[i] == '\\') {
            if (i + 5 < length && !memcmp(body + i, "\\u0000", 6)) return NULL;
            ++i; continue;
        }
        if (body[i] == '"') quoted = !quoted;
        else if (!quoted) {
            if (body[i] == '[' || body[i] == ']' || (body[i] == '{' && ++depth > 1)) return NULL;
            if (body[i] == '}' && (!depth || --depth)) return NULL;
        }
    }
    cJSON *root = cJSON_ParseWithLengthOpts(body, length + 1, NULL, true);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return NULL; }
    return root;
}
static void clear_json(cJSON *root)
{
    for (cJSON *item = root->child; item; item = item->next)
        if (item->valuestring) mbedtls_platform_zeroize(item->valuestring, strlen(item->valuestring));
    cJSON_Delete(root);
}
esp_err_t setup_parse_start(const char *body, size_t length, wifi_credentials_t *value, bool *saved, bool *direct)
{
    memset(value, 0, sizeof(*value)); *saved = false; *direct = false;
    cJSON *root = flat_object(body, length);
    if (!root) return ESP_ERR_INVALID_ARG;
    const cJSON *use = cJSON_GetObjectItemCaseSensitive(root, "useSaved");
    const cJSON *ssid = cJSON_GetObjectItemCaseSensitive(root, "ssid");
    const cJSON *password = cJSON_GetObjectItemCaseSensitive(root, "password");
    const cJSON *peer = cJSON_GetObjectItemCaseSensitive(root, "direct");
    bool peer_requested = cJSON_IsTrue(peer);
    int fields = cJSON_GetArraySize(root);
    bool valid = fields == 1 && cJSON_IsTrue(use);
    if (valid) *saved = true;
    else if (fields == (peer_requested ? 3 : 2) && cJSON_IsString(ssid) && cJSON_IsString(password)
             && strlen(ssid->valuestring) <= 32 && strlen(password->valuestring) <= 64) {
        memcpy(value->ssid, ssid->valuestring, strlen(ssid->valuestring));
        memcpy(value->password, password->valuestring, strlen(password->valuestring));
        valid = wifi_credentials_valid(value) && (!peer_requested ||
            !strncmp(value->ssid, WIFI_DIRECT_SSID_PREFIX, sizeof(WIFI_DIRECT_SSID_PREFIX)-1));
        *direct = valid && peer_requested;
    }
    clear_json(root);
    if (!valid) mbedtls_platform_zeroize(value, sizeof(*value));
    return valid ? ESP_OK : ESP_ERR_INVALID_ARG;
}
esp_err_t setup_parse_operation(const char *body, size_t length, char id[33], uint32_t *revision, bool finish)
{
    id[0] = 0; *revision = 0;
    cJSON *root = flat_object(body, length);
    if (!root) return ESP_ERR_INVALID_ARG;
    const cJSON *operation = cJSON_GetObjectItemCaseSensitive(root, "operationId");
    const cJSON *rev = cJSON_GetObjectItemCaseSensitive(root, "revision");
    bool valid = cJSON_GetArraySize(root) == (finish ? 2 : 1) && cJSON_IsString(operation)
        && token_valid(operation->valuestring);
    if (finish) valid = valid && cJSON_IsNumber(rev) && rev->valuedouble >= 1 && rev->valuedouble <= UINT32_MAX
        && rev->valuedouble == (uint32_t)rev->valuedouble;
    if (valid) {
        memcpy(id, operation->valuestring, 33);
        if (finish) *revision = (uint32_t)rev->valuedouble;
    }
    clear_json(root);
    return valid ? ESP_OK : ESP_ERR_INVALID_ARG;
}
