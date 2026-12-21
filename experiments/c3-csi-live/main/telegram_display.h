/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "detection_history.h"
#include "detection_decision.h"
#include "telegram_locale.h"

typedef struct {
    bool ready;
    detection_signals_t signals;
    int walk, motion, breath;
    unsigned walk_limit, motion_limit, breath_limit;
} telegram_measurement_t;

bool telegram_measurement_text(telegram_language_t, const telegram_measurement_t *, char *, size_t);
const char *telegram_brief_history_text(telegram_language_t, const detection_summary_t *, unsigned signals);
bool telegram_history_text(telegram_language_t, const detection_summary_t *, char *, size_t);
bool telegram_alert_text(telegram_language_t, const notification_plan_t *, notification_kind_t,
                         const notification_counts_t *, char *, size_t);
bool telegram_rule_text(telegram_language_t, const notification_plan_t *, notification_kind_t, char *, size_t);
void telegram_window_text(telegram_language_t, char *, size_t, unsigned start, unsigned end);
void telegram_repeat_text(telegram_language_t, char *, size_t, unsigned minutes);
bool telegram_plan_text(telegram_language_t, const notification_plan_t *, char *, size_t);
bool telegram_rules_text(telegram_language_t, const notification_config_t *, char *, size_t);
bool telegram_travel_text(telegram_language_t, uint32_t until, bool announce, char *, size_t);

enum { TG_SIGNALS_TEXT_SIZE = 96, TG_STATUS_REPLY_SIZE = 1280 };
void telegram_signals_text(telegram_language_t, const notification_config_t *, char [static TG_SIGNALS_TEXT_SIZE]);
