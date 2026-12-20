#!/usr/bin/env bash
set -euo pipefail

test_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
firefox_bin="$(command -v "${FIREFOX_BIN:-firefox}")"
command -v node >/dev/null
command -v openssl >/dev/null

test_tmp="$(mktemp -d)"
trap 'rm -rf -- "$test_tmp"' EXIT
mkdir "$test_tmp/profile"
openssl req -x509 -newkey rsa:2048 -nodes -days 1 \
    -subj '/CN=localhost' -keyout "$test_tmp/key.pem" -out "$test_tmp/cert.pem" \
    >"$test_tmp/certificate.log" 2>&1
FIREFOX_BIN="$firefox_bin" node "$test_dir/browser-check.mjs" "$test_tmp"
