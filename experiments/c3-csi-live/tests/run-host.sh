#!/usr/bin/env bash
set -euo pipefail

test_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
project_dir="$(cd -- "$test_dir/.." && pwd)"
: "${IDF_PATH:?Read ESP-IDF v5.4.1 export.sh before running this test.}"
json_dir="$IDF_PATH/components/json/cJSON"
if [[ ! -f "$json_dir/cJSON.c" ]]; then
    printf 'cJSON source not found in ESP-IDF: %s\n' "$json_dir" >&2
    exit 1
fi

test_tmp="$(mktemp -d)"
trap 'rm -rf -- "$test_tmp"' EXIT

cc=${CC:-cc}
# compile_objects changes directory, so resolve relative compiler paths first.
if [[ $cc == */* && $cc != /* ]]; then cc="$PWD/$cc"; fi
flags=(-std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined)

run_sanitized() {
    # LeakSanitizer is disabled for restricted environments.
    ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 "$@"
}

# Keep objects private to a single run and a single combination of flags.
compile_objects() {
    local dir=$1
    shift
    mkdir "$dir"
    (cd "$dir" && "$cc" -c "$@")
}

"$cc" "${flags[@]}" \
    -I "$project_dir/main" "$test_dir/host/notification_test.c" "$project_dir/main/notification_rules.c" \
    -o "$test_tmp/notification-test"
run_sanitized "$test_tmp/notification-test"

for cores in 1 2; do
    "$cc" "${flags[@]}" \
        -DconfigNUMBER_OF_CORES="$cores" -I "$test_dir/host" -I "$project_dir/main" \
        "$test_dir/host/dev_metrics_test.c" "$project_dir/main/dev_metrics.c" -lm -o "$test_tmp/metrics-test"
    run_sanitized "$test_tmp/metrics-test"
done

for target in ESP32S3 ESP32C3; do
    "$cc" "${flags[@]}" -O2 -ffp-contract=off -fno-fast-math \
        "-DCONFIG_IDF_TARGET_${target}=1" -I "$project_dir/main" \
        "$test_dir/host/breath_math_test.c" "$project_dir/main/detector.c" -lm -o "$test_tmp/breath-test"
    run_sanitized "$test_tmp/breath-test" > "$test_tmp/$target.scores"
done
cmp "$test_tmp/ESP32S3.scores" "$test_tmp/ESP32C3.scores"
echo 'Breathing analysis verified: C3 rounding, native score and peak parity, gaps and recovery.'

measurement_sources=(
    "$project_dir/main/detection_decision.c"
    "$project_dir/main/measurement.c" "$project_dir/main/csi_selector.c"
    "$project_dir/main/detector.c" "$project_dir/main/recovery_state.c"
)
"$cc" "${flags[@]}" \
    -I "$test_dir/host" -I "$project_dir/main" "$test_dir/host/measurement_probe_test.c" \
    "$project_dir/main/measurement_probe.c" "${measurement_sources[@]}" -lm -o "$test_tmp/measurement-probe-test"
run_sanitized "$test_tmp/measurement-probe-test"

# Exercise the same probe implementation with diagnostics enabled. Replay a
# selector change and pass its actual USB output through the PC CSV reader.
diag_flags=("${flags[@]}"
    -DCONFIG_CSI_LIVE_DEV_METRICS=1 -DCONFIG_CSI_LIVE_IMPROVED_DETECTION=1
    -I "$test_dir/host" -I "$project_dir/main")
compile_objects "$test_tmp/diag" "${diag_flags[@]}" "$project_dir/main/dev_csi.c" "${measurement_sources[@]}"
"$cc" "${diag_flags[@]}" "$test_dir/host/measurement_probe_test.c" \
    "$project_dir/main/measurement_probe.c" "$test_tmp/diag/"*.o -lm -o "$test_tmp/diag-probe"
run_sanitized "$test_tmp/diag-probe"
"$cc" "${diag_flags[@]}" "$test_dir/host/dev_csi_test.c" "$test_tmp/diag/"*.o -lm -o "$test_tmp/diag-test"
run_sanitized "$test_tmp/diag-test" > "$test_tmp/diag.txt"
python3 -B "$test_dir/csi_capture_test.py" "$test_tmp/diag.txt"

for improved in 0 1; do
    mode_flags=("${flags[@]}" -DCONFIG_CSI_LIVE_IMPROVED_DETECTION="$improved" -I "$project_dir/main")
    meter="$test_tmp/meter-$improved"
    history="$test_tmp/history-$improved"
    log="$test_tmp/debug-log-$improved.o"
    compile_objects "$meter" "${mode_flags[@]}" "${measurement_sources[@]}"
    compile_objects "$history" "${mode_flags[@]}" "$project_dir/main/notification_rules.c" "$project_dir/main/detection_history.c"
    "$cc" "${mode_flags[@]}" -c "$project_dir/main/debug_log.c" -o "$log"

    "$cc" "${mode_flags[@]}" "$test_dir/host/measurement_test.c" "$meter/"*.o -lm -o "$test_tmp/measurement-test"
    run_sanitized "$test_tmp/measurement-test"
    "$cc" "${mode_flags[@]}" "$test_dir/host/detection_test.c" "$meter/"*.o "$history/"*.o \
        -lm -o "$test_tmp/detection-test"
    run_sanitized "$test_tmp/detection-test"
    "$cc" "${mode_flags[@]}" "$test_dir/host/debug_log_test.c" "$log" -o "$test_tmp/debug-log-test"
    run_sanitized "$test_tmp/debug-log-test"
    "$cc" "${mode_flags[@]}" "$test_dir/host/calibration_test.c" "$meter/"*.o \
        "$project_dir/main/calibration.c" "$log" "$history/"*.o \
        -lm -o "$test_tmp/calibration-test"
    run_sanitized "$test_tmp/calibration-test"
done
python3 "$test_dir/replay.py" --check > "$test_tmp/replay.csv"
echo 'CSI replay verified: isolated frames, short actions, periodicity, hysteresis, gaps and notification delay.'

for reuse in 1 0; do
    "$cc" "${flags[@]}" -Wno-format-truncation -DCONFIG_CSI_LIVE_TELEGRAM_REUSE="$reuse" \
        -include "$test_dir/host/mock.h" \
        -I "$test_dir/host" -I "$project_dir/main" -I "$json_dir" \
        "$test_dir/host/test.c" \
        "$project_dir/main/telegram_api.c" "$project_dir/main/telegram_settings.c" \
        "$project_dir/main/telegram_log.c" "$project_dir/main/debug_log.c" \
        "$project_dir/main/telegram_remote.c" "$project_dir/main/telegram_display.c" "$project_dir/main/threshold_settings.c" \
        "$project_dir/main/telegram_locale.c" \
        "$project_dir/main/audit_log.c" \
        "${measurement_sources[@]}" "$project_dir/main/recovery.c" \
        "$project_dir/main/notification_rules.c" "$project_dir/main/notification_monitor.c" "$project_dir/main/detection_history.c" \
        "$project_dir/main/notification_json.c" "$project_dir/main/settings_json.c" \
        "$json_dir/cJSON.c" -Wl,--wrap=time -lm -o "$test_tmp/host-test"

    run_sanitized "$test_tmp/host-test"
done
