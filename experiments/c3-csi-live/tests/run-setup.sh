#!/usr/bin/env bash
set -euo pipefail
: "${IDF_PATH:?Read ESP-IDF v5.5.7 export.sh before running this test.}"
test_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
project_dir="$(cd -- "$test_dir/.." && pwd)"
json_dir="$IDF_PATH/components/json/cJSON"
test_tmp="$(mktemp -d)"
trap 'rm -rf -- "$test_tmp"' EXIT
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I "$test_dir/setup_host" -I "$test_dir/identity_host" -I "$project_dir/main" -I "$json_dir" \
  "$test_dir/setup_host/test.c" "$project_dir/main/setup_network_state.c" "$project_dir/main/wifi_settings.c" \
  "$json_dir/cJSON.c" -o "$test_tmp/test"
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 "$test_tmp/test"
