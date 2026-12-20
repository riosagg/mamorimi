#!/usr/bin/env bash
set -euo pipefail

installer_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_dir="$(dirname -- "$installer_dir")"
mkdir -p "$installer_dir/build"
release_build="$(mktemp -d "$installer_dir/build/release.XXXXXX")"

builds=()
for target in esp32c3 esp32s3; do
    app="$release_build/$target/app"
    provisioner="$release_build/$target/provisioner"
    mkdir -p "$app" "$provisioner"
    IDF_TARGET="$target" idf.py -C "$repo_dir/firmware" -B "$app" \
        "-DSDKCONFIG=$app/sdkconfig" \
        "-DSDKCONFIG_DEFAULTS=$repo_dir/firmware/sdkconfig.defaults;$installer_dir/app.defaults" build
    IDF_TARGET="$target" idf.py -C "$installer_dir/provisioner" -B "$provisioner" \
        "-DSDKCONFIG=$provisioner/sdkconfig" \
        "-DSDKCONFIG_DEFAULTS=$installer_dir/provisioner/ram.defaults" build
    builds+=("$app" "$provisioner")
done

npm --prefix "$installer_dir" run build -- "${builds[@]}"
