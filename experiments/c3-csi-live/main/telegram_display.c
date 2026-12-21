/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "telegram_display.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static bool complete(int length, size_t size) { return length >= 0 && (size_t)length < size; }

static void reaction(telegram_language_t language, char *text, size_t size, int score, unsigned limit,
                     notification_signal_t signal)
{
    if (score < 0 || signal == SIGNAL_UNKNOWN) snprintf(text, size, "%s", telegram_text(language, TG_TEXT_WAITING));
    else snprintf(text, size, telegram_text(language, TG_TEXT_SCORE),
                  telegram_text(language, signal == SIGNAL_DETECTED ? TG_TEXT_DETECTED : TG_TEXT_NOT_DETECTED), score, limit);
}

bool telegram_measurement_text(telegram_language_t language, const telegram_measurement_t *value, char *text, size_t size)
{
    char walk[112], motion[112], breath[144];
    detection_signals_t s = value->ready ? value->signals : (detection_signals_t){0};
    reaction(language, walk, sizeof(walk), value->walk, value->walk_limit, s.walk);
    reaction(language, motion, sizeof(motion), value->motion, value->motion_limit, s.motion);
    if (s.breath_blocked)
        snprintf(breath, sizeof(breath), "%s", telegram_text(language, TG_TEXT_MOVEMENT_AFFECTED));
    else reaction(language, breath, sizeof(breath), value->breath, value->breath_limit, s.breath);
    return complete(snprintf(text, size, telegram_text(language, TG_TEXT_MEASUREMENT),
        telegram_text(language, value->ready ? TG_TEXT_MONITORING : TG_TEXT_PREPARING), walk, motion, breath), size);
}

const char *telegram_brief_history_text(telegram_language_t language, const detection_summary_t *history, unsigned signals)
{
    signals &= DETECT_ALL;
    for (unsigned i = 0; i < HISTORY_SIGNALS; ++i) {
        if ((signals & (1U << i)) && history->count[i]) return telegram_text(language, TG_TEXT_BRIEF_ACTIVE);
    }
    bool fully_observed = signals && (history->complete & signals) == signals;
    return telegram_text(language, fully_observed ? TG_TEXT_BRIEF_QUIET : TG_TEXT_BRIEF_INCOMPLETE);
}

static const telegram_text_t signal_labels[HISTORY_SIGNALS] = {TG_TEXT_CROSSING, TG_TEXT_MOTION, TG_TEXT_BREATHING};

bool telegram_history_text(telegram_language_t language, const detection_summary_t *history,
                           char *text, size_t size)
{
    int length = snprintf(text, size, "%s", telegram_text(language, TG_TEXT_HISTORY));
    if (!complete(length, size)) return false;
    size_t used = (size_t)length;
    bool partial_count = false;
    for (unsigned i = 0; i < HISTORY_SIGNALS; ++i) {
        unsigned flag = 1U << i;
        char recent[96];
        unsigned count = history->count[i], minutes = history->minutes_ago[i];
        if (!count) {
            telegram_text_t id = history->complete & flag ? TG_TEXT_RECENT_NONE : TG_TEXT_RECENT_UNKNOWN;
            length = snprintf(recent, sizeof(recent), "%s", telegram_text(language, id));
        } else {
            if (!(history->complete & flag)) partial_count = true;
            if (minutes < 60)
                length = snprintf(recent, sizeof(recent), telegram_text(language, TG_TEXT_RECENT_WITHIN_HOUR), count);
            else
                length = snprintf(recent, sizeof(recent), telegram_text(language, TG_TEXT_RECENT_HOURS_AGO),
                                  count, (minutes + 30) / 60);
        }
        if (!complete(length, sizeof(recent))) return false;
        length = snprintf(text + used, size - used, telegram_text(language, TG_TEXT_HISTORY_LINE),
                          telegram_text(language, signal_labels[i]), recent);
        if (!complete(length, size - used)) return false;
        used += (size_t)length;
    }
    return !partial_count || complete(snprintf(text + used, size - used, "\n%s",
        telegram_text(language, TG_TEXT_HISTORY_PARTIAL)), size - used);
}

void telegram_signals_text(telegram_language_t language, const notification_config_t *config,
                           char text[static TG_SIGNALS_TEXT_SIZE])
{
    unsigned signals = notification_signals(config);
    text[0] = '\0';
    if (!signals) {
        strlcat(text, telegram_text(language, TG_TEXT_NO_SIGNALS), TG_SIGNALS_TEXT_SIZE);
        return;
    }
    for (unsigned i = 0; i < HISTORY_SIGNALS; ++i) {
        if (!(signals & (1U << i))) continue;
        if (text[0]) strlcat(text, telegram_text(language, TG_TEXT_SIGNAL_SEPARATOR), TG_SIGNALS_TEXT_SIZE);
        strlcat(text, telegram_text(language, signal_labels[i]), TG_SIGNALS_TEXT_SIZE);
    }
}

static void condition(telegram_language_t language, char *text, size_t size, unsigned value, bool selected,
                      telegram_text_t unit)
{
    if (!value || !selected) snprintf(text, size, "%s", telegram_text(language, TG_TEXT_DISABLED_CONDITION));
    else snprintf(text, size, telegram_text(language, TG_TEXT_AT_LEAST), value, telegram_text(language, unit));
}

bool telegram_rules_text(telegram_language_t language, const notification_config_t *cfg, char *text, size_t size)
{
    char hours[80], walk[40], motion[40], breath[40], quiet[40], streak[40], signals[TG_SIGNALS_TEXT_SIZE];
    if (cfg->start_minute == cfg->end_minute) snprintf(hours, sizeof(hours), "%s", telegram_text(language, TG_TEXT_ALL_DAY));
    else snprintf(hours, sizeof(hours), "%02u:%02u〜%s%02u:%02u", cfg->start_minute / 60, cfg->start_minute % 60,
                  cfg->end_minute < cfg->start_minute ? telegram_text(language, TG_TEXT_NEXT_DAY) : "",
                  cfg->end_minute / 60, cfg->end_minute % 60);
    condition(language, walk, sizeof(walk), cfg->walk_count, notification_count_selected(cfg, DETECT_WALK), TG_TEXT_COUNT_UNIT);
    condition(language, motion, sizeof(motion), cfg->motion_count, notification_count_selected(cfg, DETECT_MOTION), TG_TEXT_COUNT_UNIT);
    condition(language, breath, sizeof(breath), cfg->breath_count, notification_count_selected(cfg, DETECT_BREATH), TG_TEXT_COUNT_UNIT);
    condition(language, quiet, sizeof(quiet), cfg->quiet_minutes, true, TG_TEXT_MINUTE_UNIT);
    condition(language, streak, sizeof(streak), cfg->streak_minutes, true, TG_TEXT_MINUTE_UNIT);
    telegram_signals_text(language, cfg, signals);
    return complete(snprintf(text, size, telegram_text(language, TG_TEXT_RULES),
        telegram_text(language, cfg->enabled ? TG_TEXT_AUTO_ON : TG_TEXT_AUTO_OFF), hours,
        walk, motion, breath, quiet, streak, signals,
        telegram_text(language, cfg->all ? TG_TEXT_ALL_CONDITIONS : TG_TEXT_ANY_CONDITION),
        telegram_text(language, cfg->summary ? TG_TEXT_ON : TG_TEXT_OFF)), size);
}

bool telegram_travel_text(telegram_language_t language, uint32_t until, bool announce, char *text, size_t size)
{
    if (!until) return complete(snprintf(text, size, telegram_text(language, TG_TEXT_TRAVEL_STATE),
                                        telegram_text(language, TG_TEXT_OFF)), size);
    time_t local = (time_t)until + 9 * 3600;
    struct tm date;
    gmtime_r(&local, &date);
    return complete(snprintf(text, size, telegram_text(language, TG_TEXT_TRAVEL_ON),
        date.tm_year + 1900, date.tm_mon + 1, date.tm_mday, date.tm_hour, date.tm_min,
        telegram_text(language, announce ? TG_TEXT_ON : TG_TEXT_OFF)), size);
}

void telegram_window_text(telegram_language_t language, char *out, size_t size, unsigned start, unsigned end)
{
    if (start == end) snprintf(out, size, "%s", telegram_text(language, TG_TEXT_ALL_DAY));
    else snprintf(out, size, "%02u:%02u–%s%02u:%02u", start / 60, start % 60,
                  end < start ? telegram_text(language, TG_TEXT_NEXT_DAY) : "", end / 60, end % 60);
}

void telegram_repeat_text(telegram_language_t language, char *out, size_t size, unsigned minutes)
{
    if (minutes) snprintf(out, size, telegram_text(language, TG_TEXT_REPEAT_PERIOD), minutes);
    else snprintf(out, size, "%s", telegram_text(language, TG_TEXT_ONCE));
}

bool telegram_rule_text(telegram_language_t language, const notification_plan_t *p,
                        notification_kind_t kind, char *text, size_t size)
{
    char hours[64], duration[40];
    unsigned counts[] = {p->walk, p->motion, p->breath};
    int n = snprintf(text, size, "%s", kind == NOTICE_COUNT ? telegram_text(language, TG_TEXT_PLAN_TITLE) : "");
    if (!complete(n, size)) return false;
    size_t used = n;
    for (unsigned i = 0; i < 2; ++i) {
        if (kind != NOTICE_COUNT && kind != i) continue;
        const notification_schedule_t *s = i ? &p->idle : &p->hit;
        telegram_window_text(language, hours, sizeof(hours), s->start, s->end);
        duration[0] = '\0';
        if (i) snprintf(duration, sizeof(duration), telegram_text(language, TG_TEXT_DURATION),
                        p->minutes / 60, p->minutes % 60);
        n = snprintf(text + used, size - used, "\n%s · %s · %s%s%s\n",
                     telegram_text(language, i ? TG_TEXT_IDLE : TG_TEXT_HIT),
                     telegram_text(language, s->enabled ? TG_TEXT_ON : TG_TEXT_OFF), hours,
                     i ? " · " : "", duration);
        if (!complete(n, size - used)) return false;
        used += n;
        bool first = true;
        for (unsigned j = 0; j < HISTORY_SIGNALS; ++j) {
            if (!(s->signals & (1U << j))) continue;
            char count[16] = "";
            if (!i) snprintf(count, sizeof(count), " ×%u", counts[j]);
            n = snprintf(text + used, size - used, "%s%s%s", first ? "" : " / ",
                         telegram_text(language, signal_labels[j]), count);
            if (!complete(n, size - used)) return false;
            used += n;
            first = false;
        }
        if (first) {
            used = strlcat(text, telegram_text(language, TG_TEXT_NO_SIGNALS), size);
            if (used >= size) return false;
        }
        if (!i) {
            telegram_repeat_text(language, duration, sizeof(duration), p->repeat_minutes);
            n = snprintf(text + used, size - used, "\n%s · %s", telegram_text(language, TG_TEXT_REPEAT), duration);
            if (!complete(n, size - used)) return false;
            used += n;
        }
        if (s->exclude_start != s->exclude_end) {
            telegram_window_text(language, hours, sizeof(hours), s->exclude_start, s->exclude_end);
            n = snprintf(text + used, size - used, "\n%s %s", telegram_text(language, TG_TEXT_PAUSE), hours);
            if (!complete(n, size - used)) return false;
            used += n;
        }
    }
    if (kind != NOTICE_COUNT && kind != NOTICE_SUMMARY) return true;
    telegram_window_text(language, hours, sizeof(hours), p->summary_start, p->summary_end);
    return complete(snprintf(text + used, size - used, "\n%s · %s · %s", telegram_text(language, TG_TEXT_REPORT),
                             telegram_text(language, p->summary ? TG_TEXT_ON : TG_TEXT_OFF), hours), size - used);
}

bool telegram_plan_text(telegram_language_t language, const notification_plan_t *p, char *text, size_t size)
{
    return telegram_rule_text(language, p, NOTICE_COUNT, text, size);
}

// A zero count on an unselected detector would look like an observation.
bool telegram_alert_text(telegram_language_t language, const notification_plan_t *p, notification_kind_t kind,
                         const notification_counts_t *c, char *text, size_t size)
{
    const notification_config_t cfg = notification_plan_rule(p, kind);
    const notification_schedule_t *s = kind == NOTICE_HIT ? &p->hit : kind == NOTICE_IDLE ? &p->idle : NULL;
    telegram_text_t title = kind == NOTICE_HIT ? TG_TEXT_HIT_NOTICE :
                            kind == NOTICE_IDLE ? TG_TEXT_IDLE_NOTICE : TG_TEXT_WINDOW_SUMMARY;
    char hours[64];
    int n = snprintf(text, size, "mamorimi｜%s", telegram_text(language, title));
    if (!complete(n, size)) return false;
    size_t used = n;
    telegram_window_text(language, hours, sizeof(hours), cfg.start_minute, cfg.end_minute);
    n = snprintf(text + used, size - used, telegram_text(language, TG_TEXT_ALERT_HOURS), hours);
    if (!complete(n, size - used)) return false;
    used += n;
    if (s && s->exclude_start != s->exclude_end) {
        telegram_window_text(language, hours, sizeof(hours), s->exclude_start, s->exclude_end);
        n = snprintf(text + used, size - used, "\n%s %s", telegram_text(language, TG_TEXT_PAUSE), hours);
        if (!complete(n, size - used)) return false;
        used += n;
    }
    if (kind == NOTICE_IDLE) {
        char signals[TG_SIGNALS_TEXT_SIZE];
        telegram_signals_text(language, &cfg, signals);
        snprintf(hours, sizeof(hours), telegram_text(language, TG_TEXT_DURATION),
                 (unsigned)(c->streak / 3600), (unsigned)(c->streak / 60 % 60));
        return complete(snprintf(text + used, size - used, telegram_text(language, TG_TEXT_ALERT_DURATION),
                                 signals, hours), size - used);
    }
    const unsigned counts[] = {c->walk, c->motion, c->breath};
    const unsigned last[] = {c->last_walk, c->last_motion, c->last_breath};
    const unsigned valid[] = {c->walk_valid, c->motion_valid, c->breath_valid};
    for (unsigned i = 0; i < HISTORY_SIGNALS; ++i) {
        if (!(notification_signals(&cfg) & (1U << i))) continue;
        char when[8] = "—";
        if (last[i]) {
            unsigned minute = (last[i] - 1) / 60;
            snprintf(when, sizeof(when), "%02u:%02u", minute / 60 % 24, minute % 60);
        }
        n = snprintf(text + used, size - used, telegram_text(language, TG_TEXT_ALERT_COUNT),
                     telegram_text(language, signal_labels[i]), (unsigned long)counts[i], when,
                     (unsigned long)(valid[i] / 60));
        if (!complete(n, size - used)) return false;
        used += n;
    }
    return true;
}
