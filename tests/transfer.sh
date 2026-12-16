#!/usr/bin/env bash
# Run from the checkout on Linux. Optional stdin from tests/companion_test.py.
set -euo pipefail
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
lib=third_party/mbedtls/library
cc -std=gnu11 -Wall -I. -Iinclude -Ithird_party/cjson -Ithird_party/mbedtls/include \
    -DMBEDTLS_CONFIG_FILE='"tests/crypto_config.h"' \
    tests/transfer.c source/envelope.c third_party/cjson/cJSON.c \
    "$lib"/{aes,gcm,block_cipher,constant_time,platform_util}.c -lm -o "$tmp/test"
if [[ $# == 0 ]]; then
    python3 tests/companion_test.py | "$tmp/test"
else
    "$tmp/test" < "$1"
fi
