#!/bin/sh
# Builds and runs the vault tests with the real mbedTLS 3.6. MBEDTLS: its folder. CC: a C compiler.
set -e
cd "$(dirname "$0")/.."
out="${OUT:-/tmp}"
CC="${CC:-gcc}"
lib="$MBEDTLS/library"
opt="-O2 -std=gnu11 -Wall -Wextra -Werror"
$CC $opt -DMBEDTLS_CONFIG_FILE="\"vault_mbedtls_config.h\"" \
  -Itests -I"$MBEDTLS/include" -Itests/stubs -Ifirmware/core -Ifirmware/configs \
  tests/test_vault.c firmware/core/configuration_manager/config_logic.c \
  "$lib/aes.c" "$lib/aesni.c" "$lib/block_cipher.c" "$lib/constant_time.c" "$lib/ctr_drbg.c" "$lib/gcm.c" \
  "$lib/md.c" "$lib/pkcs5.c" "$lib/platform.c" "$lib/platform_util.c" "$lib/sha256.c" "$lib/sha512.c" \
  -o "$out/test_vault"
pids=""
for part in 0 1 2 3; do "$out/test_vault" $part & pids="$pids $!"; done
$CC $opt -Ifirmware/core tests/test_vault_scrub.c firmware/core/vault/vault_scrub_logic.c -o "$out/test_vault_scrub"
"$out/test_vault_scrub"
$CC $opt -Itests/stubs -I"$MBEDTLS/include" -Ifirmware/core -Ifirmware/configs tests/test_vault_extra.c -o "$out/test_vault_extra"
"$out/test_vault_extra"
$CC $opt -DMBEDTLS_CONFIG_FILE="\"vault_mbedtls_config.h\"" -Itests -I"$MBEDTLS/include" -Itests/stubs -Ifirmware/core \
  tests/test_card_file.c firmware/core/vault/card_file.c \
  "$lib/aes.c" "$lib/aesni.c" "$lib/block_cipher.c" "$lib/constant_time.c" "$lib/gcm.c" "$lib/md.c" \
  "$lib/platform.c" "$lib/platform_util.c" "$lib/sha256.c" "$lib/sha512.c" -o "$out/test_card_file"
"$out/test_card_file" "$out"
$CC $opt -DMBEDTLS_CONFIG_FILE="\"vault_mbedtls_config.h\"" -Itests -I"$MBEDTLS/include" -Itests/stubs -Ifirmware/core \
  -Ifirmware/configs tests/test_settings_file.c firmware/core/vault/card_file.c \
  firmware/core/configuration_manager/config_logic.c \
  "$lib/aes.c" "$lib/aesni.c" "$lib/block_cipher.c" "$lib/constant_time.c" "$lib/gcm.c" "$lib/md.c" \
  "$lib/platform.c" "$lib/platform_util.c" "$lib/sha256.c" "$lib/sha512.c" -o "$out/test_settings_file"
"$out/test_settings_file" "$out"
for p in $pids; do wait "$p"; done
