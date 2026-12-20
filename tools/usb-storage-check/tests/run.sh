#!/usr/bin/env bash
set -euo pipefail
: "${IDF_PATH:?Set IDF_PATH to ESP-IDF v5.4.1}"
dir="$(cd -- "$(dirname -- "$0")" && pwd)"
storage="$dir/../../../experiments/c3-csi-live"
c="$IDF_PATH/components"
tmp="$(mktemp -d)"
trap 'rm -rf -- "$tmp"' EXIT
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -I "$dir" -I "$dir/../main" -I "$storage/tests/storage_host" \
    -iquote "$c/esp_partition/include" -iquote "$c/esp_common/include" \
    "$dir/shadow-test.c" "$dir/../main/shadow.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 "$tmp/test"
