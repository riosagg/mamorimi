#!/usr/bin/env bash
set -euo pipefail

# Host test for the login throttle, the JSON pre-parse guard and the audit ring.
# No ESP-IDF source is needed; only the mocks in tests/host and this test.

test_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
project_dir="$(cd -- "$test_dir/.." && pwd)"

test_tmp="$(mktemp -d)"
trap 'rm -rf -- "$test_tmp"' EXIT

"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -include "$test_dir/host/mock.h" -I "$test_dir/host" -I "$project_dir/main" \
    "$test_dir/security_host/test.c" \
    "$project_dir/main/login_limits.c" "$project_dir/main/settings_json.c" \
    "$project_dir/main/audit_log.c" -o "$test_tmp/security-test"

ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 "$test_tmp/security-test"
