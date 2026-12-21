/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "telegram_locale.h"

#include <string.h>

static const char *const codes[TG_LANG_COUNT] = {"ja", "en", "zh-Hans", "es"};
static const char *const texts[TG_TEXT_MESSAGE_COUNT][TG_LANG_COUNT] = {
#define TG_MESSAGE(id, ja, en, zh, es) [TG_TEXT_##id] = {ja, en, zh, es},
#include "telegram_messages.inc"
#undef TG_MESSAGE
};

const char *telegram_language_code(telegram_language_t language)
{
    return (unsigned)language < TG_LANG_COUNT ? codes[language] : codes[TG_LANG_JA];
}

bool telegram_language_parse(const char *code, telegram_language_t *language)
{
    for (unsigned i = 0; i < TG_LANG_COUNT; ++i) {
        if (!strcmp(code, codes[i])) {
            *language = i;
            return true;
        }
    }
    return false;
}

const char *telegram_text(telegram_language_t language, telegram_text_t message)
{
    return texts[message][(unsigned)language < TG_LANG_COUNT ? language : TG_LANG_JA];
}
