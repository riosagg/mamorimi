/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"

enum {
    TG_TOKEN_SIZE = 128,
    TG_BOT_SIZE = 33,
    TG_ID_SIZE = 24,
    TG_NONCE_SIZE = 33,
    TG_POLL_SECONDS = 10,
};

typedef struct {
    char token[TG_TOKEN_SIZE];
    char bot[TG_BOT_SIZE];
    char chat[TG_ID_SIZE];
    char user[TG_ID_SIZE];
    char kind[8];
} telegram_destination_t;

// Each function returns a status code suitable for display, or NULL on success.
const char *telegram_verify_bot(telegram_destination_t *destination);
const char *telegram_find_chat(telegram_destination_t *destination, const char *nonce, int64_t *offset);
const char *telegram_send_text(const telegram_destination_t *destination, const char *text);
const char *telegram_send_test(const telegram_destination_t *destination);

typedef bool (*telegram_write_fn)(void *sink, const char *data, size_t size);
typedef struct {
    const char *filename, *caption;
    size_t size;
    void *context;
    bool (*stream)(void *context, telegram_write_fn write, void *sink);
} telegram_document_t;
const char *telegram_send_document(const telegram_destination_t *destination, const telegram_document_t *file);

const char *telegram_call(const char *token, const char *method, const char *body, cJSON **output);
// Only the normal receiver can yield to an outgoing job. Pairing has its own short lookup.
const char *telegram_poll_updates(const char *token, const char *body, cJSON **output);

// Connection reuse counters for the shared Telegram HTTP client. end_cycle
// closes the link at the end of a worker cycle; reset also clears the counters.
typedef struct {
    unsigned attempts, reused, discarded, last_ms;
} telegram_reuse_t;
void telegram_reuse_stats(telegram_reuse_t *output);
void telegram_reuse_end_cycle(void);
void telegram_reuse_reset(void);
int64_t telegram_id(const cJSON *object, const char *field);
int64_t telegram_last_update(void);
unsigned telegram_retry_after(void);
// The label is a prefix of text and is used as the reply mention.
typedef struct {
    int64_t user;
    const char *label;
} telegram_mention_t;
const char *telegram_send_message(const telegram_destination_t *destination, const char *text,
                                  const char *markup, int64_t reply_to, const telegram_mention_t *mention,
                                  int64_t *message_id);
