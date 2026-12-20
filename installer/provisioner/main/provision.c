#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bootloader_random.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "esp_efuse.h"
#include "esp_efuse_chip.h"
#include "esp_efuse_table.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "g2_identity.h"
#include "mbedtls/pk.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/rsa.h"

#define PREFIX "MIMAMORI_INSTALL 1 "
#define REQUEST "MIMAMORI_CMD"
#define TICKET_SIZE 16
#define PUBLIC_KEY_MAX 384
#define COMMAND_SIZE (PUBLIC_KEY_MAX * 2 + 80)
#define RSA_BYTES 256

typedef enum { UART_LINK, USB_LINK } link_kind_t;

typedef struct {
    link_kind_t kind;
    bool enabled;
    size_t used;
    bool overflow;
    char line[COMMAND_SIZE];
} link_t;

static bool start_uart(void)
{
    const uart_config_t config = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    return uart_param_config(UART_NUM_0, &config) == ESP_OK &&
           uart_driver_install(UART_NUM_0, 1024, 0, 0, NULL, 0) == ESP_OK;
}

static bool start_usb(void)
{
    usb_serial_jtag_driver_config_t config = { .rx_buffer_size = 1024, .tx_buffer_size = 1024 };
    return usb_serial_jtag_driver_install(&config) == ESP_OK;
}

static void send_line(const link_t *link, const char *line)
{
    if (!link->enabled) {
        return;
    }
    const size_t size = strlen(line);
    if (link->kind == UART_LINK) {
        uart_write_bytes(UART_NUM_0, line, size);
    } else if (usb_serial_jtag_is_connected()) {
        usb_serial_jtag_write_bytes(line, size, pdMS_TO_TICKS(150));
    }
}

static bool read_line(link_t *link)
{
    if (!link->enabled) {
        return false;
    }
    uint8_t bytes[64];
    const int received = link->kind == UART_LINK ?
        uart_read_bytes(UART_NUM_0, bytes, sizeof(bytes), 0) :
        usb_serial_jtag_read_bytes(bytes, sizeof(bytes), 0);
    for (int i = 0; i < received; ++i) {
        const unsigned char ch = bytes[i];
        if (ch == '\n') {
            link->line[link->used] = '\0';
            const bool valid = !link->overflow &&
                               strncmp(link->line, REQUEST " ", sizeof(REQUEST)) == 0;
            link->used = 0;
            link->overflow = false;
            if (valid) {
                return true;
            }
        } else if (ch != '\r') {
            if (ch < ' ' || ch > '~' || link->used == sizeof(link->line) - 1) {
                link->overflow = true;
            } else if (!link->overflow) {
                link->line[link->used++] = (char)ch;
            }
        }
    }
    return false;
}

static hmac_key_id_t unused_slot(void)
{
    if (esp_efuse_read_field_bit(ESP_EFUSE_WR_DIS_RD_DIS)) {
        return HMAC_KEY_MAX;
    }
    for (hmac_key_id_t slot = HMAC_KEY0; slot < HMAC_KEY_MAX; ++slot) {
        if (esp_efuse_key_block_unused((esp_efuse_block_t)(EFUSE_BLK_KEY0 + slot))) {
            return slot;
        }
    }
    return HMAC_KEY_MAX;
}

static int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    return ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
}

static bool load_transport_key(char *line, bool initialize, hmac_key_id_t slot, const char *ticket,
                               mbedtls_pk_context *key)
{
    char *rest;
    strtok_r(line, " ", &rest);
    const char *command = strtok_r(NULL, " ", &rest);
    const char *requested_slot = strtok_r(NULL, " ", &rest);
    const char *requested_ticket = strtok_r(NULL, " ", &rest);
    const char *hex = strtok_r(NULL, " ", &rest);
    if (!command || strcmp(command, initialize ? "PROVISION" : "READ") != 0 ||
        !requested_slot || strlen(requested_slot) != 1 || requested_slot[0] != '0' + slot ||
        !requested_ticket || strcmp(requested_ticket, ticket) != 0 ||
        !hex || strtok_r(NULL, " ", &rest)) {
        return false;
    }
    uint8_t der[PUBLIC_KEY_MAX];
    const size_t hex_size = strlen(hex);
    if (hex_size < 2 || hex_size > 2 * sizeof(der) || hex_size % 2 != 0) {
        return false;
    }
    for (size_t i = 0; i < hex_size / 2; ++i) {
        const int hi = hex_digit(hex[2 * i]);
        const int lo = hex_digit(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        der[i] = (uint8_t)((hi << 4) | lo);
    }
    return mbedtls_pk_parse_public_key(key, der, hex_size / 2) == 0 &&
           mbedtls_pk_can_do(key, MBEDTLS_PK_RSA) && mbedtls_pk_get_bitlen(key) == 2048 &&
           mbedtls_rsa_set_padding(mbedtls_pk_rsa(*key), MBEDTLS_RSA_PKCS_V21, MBEDTLS_MD_SHA256) == 0;
}

static bool prepare_key(hmac_key_id_t slot)
{
    hmac_key_id_t rechecked;
    if (g2_key_slot(HMAC_KEY_MAX, &rechecked) != ESP_ERR_NOT_FOUND || unused_slot() != slot) {
        return false;
    }
    const esp_efuse_block_t block = (esp_efuse_block_t)(EFUSE_BLK_KEY0 + slot);
    uint8_t raw[32];
    esp_fill_random(raw, sizeof(raw));
    const esp_err_t err = esp_efuse_write_key(block, ESP_EFUSE_KEY_PURPOSE_HMAC_UP, raw, sizeof(raw));
    mbedtls_platform_zeroize(raw, sizeof(raw));
    return err == ESP_OK && g2_key_slot(HMAC_KEY_MAX, &rechecked) == ESP_OK && rechecked == slot;
}

static int random_bytes(void *unused, unsigned char *output, size_t size)
{
    (void)unused;
    esp_fill_random(output, size);
    return 0;
}

static void respond(link_t *link, bool initialize, hmac_key_id_t slot, const uint8_t *nonce,
                    const char *ticket)
{
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    if (!load_transport_key(link->line, initialize, slot, ticket, &key)) {
        mbedtls_pk_free(&key);
        send_line(link, PREFIX "ERROR invalid-request\n");
        return;
    }
    uint8_t message[TICKET_SIZE + G2_IDENTITY_SIZE];
    memcpy(message, nonce, TICKET_SIZE);
    uint8_t sealed[RSA_BYTES];
    size_t written = 0;
    bootloader_random_enable();
    const bool key_ready = !initialize || prepare_key(slot);
    const bool success = key_ready && g2_identity_read(slot, message + TICKET_SIZE) == ESP_OK &&
        mbedtls_pk_encrypt(&key, message, sizeof(message), sealed, &written, sizeof(sealed),
                           random_bytes, NULL) == 0 && written == sizeof(sealed);
    bootloader_random_disable();
    mbedtls_platform_zeroize(message, sizeof(message));
    mbedtls_pk_free(&key);
    if (success) {
        char reply[sizeof(PREFIX "SEALED ") + 2 * RSA_BYTES + 1] = PREFIX "SEALED ";
        char *body = reply + sizeof(PREFIX "SEALED ") - 1;
        g2_encode_hex(sealed, sizeof(sealed), body);
        body[2 * RSA_BYTES] = '\n';
        send_line(link, reply);
    } else {
        send_line(link, key_ready ? PREFIX "ERROR sealing\n" : PREFIX "ERROR key-write\n");
    }
}

void app_main(void)
{
    link_t links[] = {
        { .kind = UART_LINK, .enabled = start_uart() },
        { .kind = USB_LINK, .enabled = start_usb() },
    };
    hmac_key_id_t slot;
    const esp_err_t current = g2_key_slot(HMAC_KEY_MAX, &slot);
    const bool initialize = current == ESP_ERR_NOT_FOUND;
    if (initialize) {
        slot = unused_slot();
    }
    char status[100];
    char ticket[2 * TICKET_SIZE + 1] = {0};
    uint8_t nonce[TICKET_SIZE];
    const bool can_proceed = (current == ESP_OK || initialize) && slot != HMAC_KEY_MAX;
    if (can_proceed) {
        bootloader_random_enable();
        esp_fill_random(nonce, sizeof(nonce));
        bootloader_random_disable();
        g2_encode_hex(nonce, sizeof(nonce), ticket);
        snprintf(status, sizeof(status), PREFIX "READY %s %u %s\n",
                 initialize ? "initialize" : "reuse", (unsigned)slot, ticket);
    } else {
        snprintf(status, sizeof(status), PREFIX "ERROR %s\n", initialize ? "no-key-slot" : "ambiguous-key");
    }

    int64_t next_status = 0;
    const int64_t deadline = esp_timer_get_time() + (can_proceed ? 180000000 : 4000000);
    while (esp_timer_get_time() < deadline) {
        const int64_t now = esp_timer_get_time();
        if (now >= next_status) {
            send_line(&links[0], status);
            send_line(&links[1], status);
            next_status = now + 1000000;
        }
        for (size_t i = 0; can_proceed && i < sizeof(links) / sizeof(links[0]); ++i) {
            if (read_line(&links[i])) {
                respond(&links[i], initialize, slot, nonce, ticket);
                return;
            }
        }
        vTaskDelay(1);
    }
}
