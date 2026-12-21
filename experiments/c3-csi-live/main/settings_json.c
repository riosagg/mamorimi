/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "settings_json.h"

#include <stdbool.h>

// Pre-parse structure scan for small request bodies.
//
// cJSON parses recursively, so a deeply nested body costs HTTP-task stack before
// any field-level validation runs. This pass rejects bodies that are not a
// shallow object of scalar values *before* cJSON sees them. Telegram responses
// are not routed through it: the Bot API legitimately nests objects and arrays.
//
// Braces and quotes are tracked only outside string literals, so quoted braces
// and escaped quotes cannot bypass the depth limit. Standard escapes keep
// working; \u0000 is rejected because cJSON would store an embedded NUL that
// truncates field values.

// The caller's request buffer is 640 bytes; a longer body is not a settings
// request and is rejected before cJSON is called.
enum { SETTINGS_JSON_MAX = 640 };

static bool scan(const char *body, size_t length, unsigned max_depth)
{
    if (!body || !length || length > SETTINGS_JSON_MAX) return false;
    if (body[0] != '{') return false;
    unsigned depth = 0, depth_at_close = 0;
    bool quoted = false, escaped = false, closed = false, content = false;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char ch = (unsigned char)body[i];
        if (closed) {
            // Only whitespace may follow the single top-level object.
            if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') return false;
            continue;
        }
        if (quoted) {
            if (escaped) {
                escaped = false;
                // \u0000 makes cJSON store an embedded NUL that truncates field
                // values, so it is rejected here before parsing. Hex digits of
                // other escapes are ordinary characters and need no special case.
                if (ch == 'u' && i + 4 < length && body[i + 1] == '0' && body[i + 2] == '0'
                    && body[i + 3] == '0' && body[i + 4] == '0') {
                    return false;
                }
                continue;
            }
            if (ch == '\\') {
                escaped = true;
                continue;
            }
            if (ch == '"') {
                quoted = false;
                continue;
            }
            if (ch < 0x20) return false; // Raw control characters are invalid JSON.
            content = true;
            continue;
        }
        switch (ch) {
        case '"':
            quoted = true;
            content = true;
            break;
        case '{':
            if (++depth > max_depth) return false;
            content = true;
            break;
        case '}':
            if (!depth) return false;
            depth_at_close = depth;
            if (--depth == 0) closed = true;
            break;
        case '[':
        case ']':
            return false; // Settings bodies never carry arrays.
        case ' ':
        case '\t':
        case '\r':
        case '\n':
        case ':':
        case ',':
            break;
        default:
            content = true;
            break;
        }
    }
    // A body whose only content was the closing brace is empty, not an object.
    return !quoted && !escaped && closed && depth_at_close == 1 && content;
}

bool settings_json_flat_object(const char *body, size_t length)
{
    return settings_json_object(body, length, 1);
}

bool settings_json_object(const char *body, size_t length, unsigned max_depth)
{
    if (!max_depth) return false;
    return scan(body, length, max_depth);
}
