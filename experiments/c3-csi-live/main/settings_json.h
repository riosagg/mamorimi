/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

// Pre-parse structural checks for small JSON request bodies.
//
// cJSON parses recursively, so a deeply nested body costs stack in the HTTP
// task before any field-level validation runs. These helpers reject bodies that
// are not a shallow object of scalar values *before* cJSON sees them. They are
// deliberately narrow: Telegram responses keep using cJSON as before because
// Bot API results legitimately nest objects and arrays.
//
// The scanners count braces only outside string literals, so quoted braces and
// escaped quotes cannot bypass the limit. Non-ASCII text passes through
// unchanged; only structural characters are interpreted.

// Accepts exactly one JSON object whose values are all scalars (depth 1).
// Rejects arrays, nested objects, trailing data, duplicate-free requirement is
// left to cJSON, and \u0000 escapes that produce embedded NUL characters.
bool settings_json_flat_object(const char *body, size_t length);

// General form: one JSON object nested at most max_depth levels.
bool settings_json_object(const char *body, size_t length, unsigned max_depth);
