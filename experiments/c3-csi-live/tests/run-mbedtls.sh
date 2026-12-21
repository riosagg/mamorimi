#!/usr/bin/env bash
set -euo pipefail
: "${IDF_PATH:?Read ESP-IDF v5.5.7 export.sh before running this test.}"
test_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
project_dir="$(cd -- "$test_dir/.." && pwd)"
components="$IDF_PATH/components"
mbed_source="$components/mbedtls/mbedtls"

# mbedx509 depends on mbedcrypto. Share this build only within this run.
suite=${1:-both}
case "$suite" in
    identity|both) target=mbedx509 ;;
    storage) target=mbedcrypto ;;
    *) echo "Usage: $0 [identity|storage|both]" >&2; exit 2 ;;
esac
test_tmp="$(mktemp -d)"
trap 'rm -rf -- "$test_tmp"' EXIT
if ! {
    cmake -S "$mbed_source" -B "$test_tmp/mbed" -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF &&
    cmake --build "$test_tmp/mbed" --target "$target" -j 4
} >"$test_tmp/build.log" 2>&1; then
    tail -n 50 "$test_tmp/build.log" >&2
    exit 1
fi

flags=(-std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined)
lib="$test_tmp/mbed/library"
if [[ $suite != storage ]]; then
    "${CC:-cc}" "${flags[@]}" -Wno-misleading-indentation \
        -I "$test_dir/identity_host" -I "$project_dir/main" -I "$mbed_source/include" \
        "$test_dir/identity_host/test.c" "$project_dir/main/dashboard_access.c" \
        "$project_dir/main/device_identity.c" "$project_dir/main/wifi_settings.c" \
        "$lib/libmbedx509.a" "$lib/libmbedcrypto.a" -o "$test_tmp/identity"
    ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 "$test_tmp/identity"
fi

if [[ $suite != identity ]]; then
    probe_dir="$project_dir/../../tools/usb-storage-check/main"
    "${CC:-cc}" "${flags[@]}" \
        -I "$probe_dir" -I "$test_dir/storage_host" -I "$project_dir/main" -I "$mbed_source/include" \
        -iquote "$components/nvs_flash/include" -iquote "$components/nvs_sec_provider/include" \
        -iquote "$components/esp_partition/include" -iquote "$components/esp_common/include" \
        -iquote "$components/esp_hw_support/include" -iquote "$components/hal/include" \
        -iquote "$components/soc/esp32c3/include" \
        -iquote "$components/efuse/include" -iquote "$components/efuse/esp32c3/include" \
        "$test_dir/storage_host/test.c" "$probe_dir/check.c" "$project_dir/main/user_storage.c" \
        "$project_dir/main/storage_key.c" "$lib/libmbedcrypto.a" -o "$test_tmp/storage"
    ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 "$test_tmp/storage"
fi
