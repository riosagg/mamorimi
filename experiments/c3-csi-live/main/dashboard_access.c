/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "dashboard_access.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "device_identity.h"

#include "bootloader_random.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mbedtls/ecp.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "mbedtls/x509_crt.h"

enum {
    KEY_BYTES = DASH_KEY_HEX / 2,
    HASH_BYTES = 32,
    PASSWORD_ROUNDS = 100000,
    LEGACY_PASSWORD_MIN_BYTES = 12,
    SESSION_COUNT = 3,
    SESSION_SECONDS = 8 * 60 * 60,
};

typedef struct {
    uint8_t salt[16];
    uint8_t hash[HASH_BYTES];
} password_record_t;

typedef struct {
    uint16_t cert_length;
    uint16_t key_length;
    unsigned char cert[512];
    unsigned char key[180];
} tls_record_t;

static nvs_handle_t credentials;
static nvs_handle_t device_credentials;
static uint8_t setup_secret[KEY_BYTES];
static password_record_t viewer;
static bool viewer_set;
static tls_record_t identity;
static struct {
    int64_t expires;
    uint8_t hash[HASH_BYTES];
} sessions[SESSION_COUNT];

static void hex_key(const uint8_t data[KEY_BYTES], char output[DASH_KEY_HEX + 1])
{
    static const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < KEY_BYTES; ++i) {
        output[2 * i] = digits[data[i] >> 4];
        output[2 * i + 1] = digits[data[i] & 15];
    }
    output[DASH_KEY_HEX] = '\0';
}

static bool matches(const uint8_t *a, const uint8_t *b, size_t size)
{
    unsigned difference = 0;
    for (size_t i = 0; i < size; ++i) {
        difference |= a[i] ^ b[i];
    }
    return difference == 0;
}

static esp_err_t save_blob(const char *key, const void *data, size_t size)
{
    esp_err_t error = nvs_set_blob(credentials, key, data, size);
    return error == ESP_OK ? nvs_commit(credentials) : error;
}

esp_err_t dashboard_access_init(nvs_handle_t store, nvs_handle_t identity_store)
{
    credentials = store;
    device_credentials = identity_store;
    viewer_set = false;
    memset(sessions, 0, sizeof(sessions));
    size_t size = sizeof(setup_secret);
    esp_err_t error = nvs_get_blob(device_credentials, "setup_key1", setup_secret, &size);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        size = sizeof(setup_secret);
        error = nvs_get_blob(credentials, "browser_key", setup_secret, &size);
        if (error == ESP_OK && size != sizeof(setup_secret)) return ESP_ERR_INVALID_SIZE;
        if (error == ESP_ERR_NVS_NOT_FOUND) {
            bootloader_random_enable();
            esp_fill_random(setup_secret, sizeof(setup_secret));
            bootloader_random_disable();
            error = ESP_OK;
        }
        if (error == ESP_OK) error = nvs_set_blob(device_credentials, "setup_key1", setup_secret, sizeof(setup_secret));
        if (error == ESP_OK) error = nvs_commit(device_credentials);
        if (error == ESP_OK) {
            uint8_t verified[KEY_BYTES];size = sizeof(verified);
            error = nvs_get_blob(device_credentials, "setup_key1", verified, &size);
            if (error == ESP_OK && (size != sizeof(verified) || !matches(verified, setup_secret, sizeof(verified))))
                error = ESP_ERR_INVALID_STATE;
            mbedtls_platform_zeroize(verified, sizeof(verified));
        }
    }
    if (error != ESP_OK || size != sizeof(setup_secret)) return error == ESP_OK ? ESP_ERR_INVALID_SIZE : error;
    size = sizeof(viewer);
    error = nvs_get_blob(credentials, "viewer_pwd1", &viewer, &size);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (error != ESP_OK || size != sizeof(viewer)) {
        return error == ESP_OK ? ESP_ERR_INVALID_SIZE : error;
    }
    viewer_set = true;
    return ESP_OK;
}

static esp_err_t ap_password(const char *context, char output[static DASH_KEY_HEX + 1])
{
    uint8_t hash[HASH_BYTES];
    const mbedtls_md_info_t *sha256 = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    int error = mbedtls_md_hmac(sha256, setup_secret, sizeof(setup_secret),
        (const uint8_t *)context, strlen(context), hash);
    if (!error) hex_key(hash, output);
    mbedtls_platform_zeroize(hash, sizeof(hash));
    return error ? ESP_FAIL : ESP_OK;
}

esp_err_t dashboard_ap_password(char output[static DASH_KEY_HEX + 1])
{
    // Keep the original derivation so printed setup cards continue to work.
    return ap_password("Mimamori setup WPA", output);
}

esp_err_t dashboard_direct_password(char output[static DASH_KEY_HEX + 1])
{
    esp_err_t result = ap_password("mamorimi direct WPA", output);
    // 64 bits from the device secret and short enough to type on the second board.
    mbedtls_platform_zeroize(output+16, DASH_KEY_HEX+1-16);
    return result;
}

bool dashboard_password_set(void)
{
    return viewer_set;
}

// Keep the SDK's PBKDF2-HMAC-SHA256 implementation and password parameters
// unchanged; CPU frequency is configured separately for each target.
static int digest(const char *password, size_t length, const uint8_t salt[16], uint8_t output[HASH_BYTES])
{
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const uint8_t *)password, length,
                                         salt, 16, PASSWORD_ROUNDS, HASH_BYTES, output);
}

// Count Unicode scalar values, as the dashboard does. Hash the original bytes.
bool dashboard_new_password_valid(const char *password, size_t length)
{
    if (!password || length < DASH_PASSWORD_MIN_CHARS || length > DASH_PASSWORD_MAX_BYTES) {
        return false;
    }
    const uint8_t *bytes = (const uint8_t *)password;
    size_t characters = 0;
    for (size_t i = 0; i < length; ++characters) {
        uint8_t first = bytes[i++];
        if (first == 0) return false;
        if (first < 0x80) continue;
        if (first < 0xc2 || first > 0xf4) return false;

        size_t extra = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (length - i < extra) return false;
        // Exclude overlong sequences, UTF-16 surrogates and values above U+10FFFF.
        uint8_t second = bytes[i];
        if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
            (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90)) {
            return false;
        }
        for (size_t j = 0; j < extra; ++j) {
            if ((bytes[i++] & 0xc0) != 0x80) return false;
        }
    }
    return characters >= DASH_PASSWORD_MIN_CHARS;
}

esp_err_t dashboard_password_save(const char *password, size_t length)
{
    if (!dashboard_new_password_valid(password, length)) {
        return ESP_ERR_INVALID_ARG;
    }
    password_record_t next;
    esp_fill_random(next.salt, sizeof(next.salt));
    int result = digest(password, length, next.salt, next.hash);
    esp_err_t error = result ? ESP_FAIL : save_blob("viewer_pwd1", &next, sizeof(next));
    if (error == ESP_OK) {
        viewer = next;
        viewer_set = true;
        memset(sessions, 0, sizeof(sessions));
    }
    mbedtls_platform_zeroize(&next, sizeof(next));
    return error;
}

bool dashboard_password_matches(const char *password, size_t length)
{
    return dashboard_password_verify(password, length, NULL);
}

bool dashboard_password_verify(const char *password, size_t length, unsigned *elapsed_us)
{
    if (elapsed_us) *elapsed_us = 0;
    // Older versions accepted fewer than 12 characters if they occupied at least 12 bytes.
    if (!viewer_set || length < LEGACY_PASSWORD_MIN_BYTES || length > DASH_PASSWORD_MAX_BYTES) {
        return false;
    }
    int64_t started = esp_timer_get_time();
    uint8_t hash[HASH_BYTES];
    bool ok = digest(password, length, viewer.salt, hash) == 0 && matches(hash, viewer.hash, sizeof(hash));
    mbedtls_platform_zeroize(hash, sizeof(hash));
    if (elapsed_us) *elapsed_us = (unsigned)(esp_timer_get_time() - started);
    return ok;
}

// Derive with a fixed built-in dummy password and salt so the cost of the
// unchanged PBKDF2 parameters can be compared between builds on the device.
// No stored password, salt or secret is read or written here.
bool dashboard_password_benchmark(unsigned *elapsed_us)
{
    static const char password[] = "Mimamori benchmark password 2026";
    static const uint8_t salt[16] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                     0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
    uint8_t hash[HASH_BYTES];
    int64_t started = esp_timer_get_time();
    int result = digest(password, sizeof(password) - 1, salt, hash);
    if (elapsed_us) *elapsed_us = (unsigned)(esp_timer_get_time() - started);
    mbedtls_platform_zeroize(hash, sizeof(hash));
    return result == 0;
}

void dashboard_session_start(char output[static DASH_KEY_HEX + 1])
{
    unsigned slot = 0;
    for (unsigned i = 1; i < SESSION_COUNT; ++i) {
        if (sessions[i].expires < sessions[slot].expires) {
            slot = i;
        }
    }
    uint8_t token[KEY_BYTES];
    esp_fill_random(token, sizeof(token));
    hex_key(token, output);
    mbedtls_sha256((const uint8_t *)output, DASH_KEY_HEX, sessions[slot].hash, 0);
    sessions[slot].expires = esp_timer_get_time() + (int64_t)SESSION_SECONDS * 1000000;
    mbedtls_platform_zeroize(token, sizeof(token));
}

static int session_for(const char *cookies)
{
    static const char name[] = "mimamori_view=";
    while (*cookies) {
        cookies += strspn(cookies, "; ");
        size_t length = strcspn(cookies, ";");
        if (length == sizeof(name) - 1 + DASH_KEY_HEX && !strncmp(cookies, name, sizeof(name) - 1)) {
            uint8_t hash[HASH_BYTES];
            mbedtls_sha256((const uint8_t *)(cookies + sizeof(name) - 1), DASH_KEY_HEX, hash, 0);
            int64_t now = esp_timer_get_time();
            for (unsigned i = 0; i < SESSION_COUNT; ++i) {
                if (sessions[i].expires > now && matches(hash, sessions[i].hash, sizeof(hash))) {
                    return i;
                }
            }
        }
        cookies += length;
    }
    return -1;
}

bool dashboard_session_matches(const char *cookies)
{
    return session_for(cookies) >= 0;
}

void dashboard_session_end(const char *cookies)
{
    int slot = session_for(cookies);
    if (slot >= 0) {
        memset(&sessions[slot], 0, sizeof(sessions[slot]));
    }
}

static int random_bytes(void *ctx, unsigned char *output, size_t size)
{
    (void)ctx;
    esp_fill_random(output, size);
    return 0;
}

static esp_err_t create_identity(bool reuse_key)
{
    mbedtls_pk_context key;
    mbedtls_x509write_cert cert;
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&cert);
    esp_err_t result = ESP_FAIL;
    uint8_t serial[16];
    esp_fill_random(serial, sizeof(serial));
    serial[0] = (serial[0] & 0x7f) | 1;
    mbedtls_x509write_crt_set_version(&cert, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&cert, MBEDTLS_MD_SHA256);
    int key_result = reuse_key
        ? mbedtls_pk_parse_key(&key, identity.key + sizeof(identity.key) - identity.key_length, identity.key_length, NULL, 0, random_bytes, NULL)
        : mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if (!reuse_key && !key_result) key_result = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), random_bytes, NULL);
    char dns[DEVICE_HOST_LENGTH + 7];
    snprintf(dns,sizeof(dns),"%s.local",device_hostname());
    mbedtls_x509_san_list san = {.node = {.type = MBEDTLS_X509_SAN_DNS_NAME,
        .san = {.unstructured_name = {.p = (unsigned char *)dns, .len = strlen(dns)}}}};
    if (key_result
        || mbedtls_x509write_crt_set_subject_alternative_name(&cert, &san)
        || mbedtls_x509write_crt_set_subject_name(&cert, "CN=mamorimi Dashboard")
        || mbedtls_x509write_crt_set_issuer_name(&cert, "CN=mamorimi Dashboard")
        || mbedtls_x509write_crt_set_serial_raw(&cert, serial, sizeof(serial))
        || mbedtls_x509write_crt_set_validity(&cert, "20240101000000", "20491231235959")
        || mbedtls_x509write_crt_set_key_usage(&cert, MBEDTLS_X509_KU_DIGITAL_SIGNATURE)) {
        goto done;
    }
    mbedtls_x509write_crt_set_subject_key(&cert, &key);
    mbedtls_x509write_crt_set_issuer_key(&cert, &key);
    int cert_size = mbedtls_x509write_crt_der(&cert, identity.cert, sizeof(identity.cert), random_bytes, NULL);
    int key_size = mbedtls_pk_write_key_der(&key, identity.key, sizeof(identity.key));
    if (cert_size <= 0 || key_size <= 0) {
        goto done;
    }
    identity.cert_length = cert_size;
    identity.key_length = key_size;
    result = nvs_set_blob(device_credentials, "tls_dns3", &identity, sizeof(identity));
    if (result == ESP_OK) result = nvs_commit(device_credentials);
    if (result == ESP_OK) {
        tls_record_t *verified = malloc(sizeof(*verified));
        if (!verified) result = ESP_ERR_NO_MEM;
        else {
            size_t size = sizeof(*verified);
            result = nvs_get_blob(device_credentials, "tls_dns3", verified, &size);
            if (result == ESP_OK && (size != sizeof(*verified) || memcmp(verified, &identity, size))) result = ESP_ERR_INVALID_STATE;
            mbedtls_platform_zeroize(verified, sizeof(*verified)); free(verified);
        }
    }
done:
    mbedtls_x509write_crt_free(&cert);
    mbedtls_pk_free(&key);
    return result;
}

esp_err_t dashboard_tls_get(dashboard_tls_t *tls)
{
    size_t size = sizeof(identity);
    esp_err_t result = nvs_get_blob(device_credentials, "tls_dns3", &identity, &size);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        size = sizeof(identity);
        // Reissue for the new DNS name with the same key. Keep prior TLS records
        // untouched so the previous firmware can still read its certificate.
        result = nvs_get_blob(device_credentials, "tls_dns2", &identity, &size);
        if (result == ESP_ERR_NVS_NOT_FOUND) {
            size = sizeof(identity);
            result = nvs_get_blob(device_credentials, "tls_dns1", &identity, &size);
        }
        if (result == ESP_ERR_NVS_NOT_FOUND) {
            size = sizeof(identity);
            result = nvs_get_blob(credentials, "dashboard_tls1", &identity, &size);
        }
        bool reuse = result == ESP_OK;
        if (reuse && (size != sizeof(identity) || !identity.key_length || identity.key_length > sizeof(identity.key))) return ESP_ERR_INVALID_SIZE;
        if (result != ESP_OK && result != ESP_ERR_NVS_NOT_FOUND) return result;
        result = create_identity(reuse);
        size = sizeof(identity);
    }
    if (result != ESP_OK) {
        return result;
    }
    if (size != sizeof(identity) || !identity.cert_length || identity.cert_length > sizeof(identity.cert)
        || !identity.key_length || identity.key_length > sizeof(identity.key)) {
        return ESP_ERR_INVALID_SIZE;
    }
    *tls = (dashboard_tls_t){
        .cert = identity.cert + sizeof(identity.cert) - identity.cert_length,
        .cert_length = identity.cert_length,
        .key = identity.key + sizeof(identity.key) - identity.key_length,
        .key_length = identity.key_length,
    };
    return ESP_OK;
}

bool dashboard_fingerprint(char output[65])
{
    uint8_t digest[32];
    if (!identity.cert_length || identity.cert_length > sizeof(identity.cert)) return false;
    if (mbedtls_sha256(identity.cert + sizeof(identity.cert) - identity.cert_length, identity.cert_length, digest, 0)) return false;
    for (unsigned i=0; i<sizeof(digest); ++i) snprintf(output+2*i,3,"%02x",digest[i]);
    return true;
}
