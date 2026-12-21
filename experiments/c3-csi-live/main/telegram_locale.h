/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>

typedef enum {
    TG_LANG_JA,
    TG_LANG_EN,
    TG_LANG_ZH_HANS,
    TG_LANG_ES,
    TG_LANG_COUNT,
} telegram_language_t;

typedef enum {
#define TG_MESSAGE(id, ja, en, zh, es) TG_TEXT_##id,
#include "telegram_messages.inc"
#undef TG_MESSAGE
    TG_TEXT_MESSAGE_COUNT,
} telegram_text_t;

const char *telegram_language_code(telegram_language_t language);
bool telegram_language_parse(const char *code, telegram_language_t *language);
const char *telegram_text(telegram_language_t language, telegram_text_t message);
