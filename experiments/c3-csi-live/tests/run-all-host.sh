#!/usr/bin/env bash
set -euo pipefail

test_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
for suite in security host setup mbedtls; do
    echo "Running run-$suite.sh"
    bash "$test_dir/run-$suite.sh"
done
