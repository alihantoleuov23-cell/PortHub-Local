#!/usr/bin/env bash
# Builds hactool (github.com/SciresM/hactool, ISC licence) as an Android executable for PortHub's .nsp/.xci
# converter. Output: app/src/main/jniLibs/<abi>/libhactool.so (named .so so Android extracts it to the app's
# native library folder, where it may be executed).
#   tools/build-hactool.sh <path to a hactool checkout> [<NDK dir>]
set -euo pipefail
SRC="${1:?hactool source dir}"
NDK="${2:-${ANDROID_NDK_HOME:-$LOCALAPPDATA/Android/Sdk/ndk-dl/android-ndk-r27c}}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin | head -1)"
CLANG="$BIN/clang"; [ -x "$CLANG" ] || CLANG="$BIN/clang.exe"
API=26
CFLAGS="-O2 -std=gnu11 -fPIE -w -D_BSD_SOURCE -D_POSIX_SOURCE -D_POSIX_C_SOURCE=200112L -D_DEFAULT_SOURCE -D_FILE_OFFSET_BITS=64"
# Work on a copy: Android's libc keeps FILE opaque, so hactool's "base_file++" marker (only used by the
# fake-base option, never by PortHub) becomes an explicit non-null marker.
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
cp -r "$SRC"/. "$WORK"/; SRC="$WORK"
sed -i 's|nca_ctx.tool_ctx->base_file++;|nca_ctx.tool_ctx->base_file = (FILE *)(uintptr_t)1;|' "$SRC/main.c"
grep -q '(FILE \*)(uintptr_t)1' "$SRC/main.c"
SOURCES=$(cd "$SRC" && ls *.c | sed "s|^|$SRC/|")
MBED=$(ls "$SRC"/mbedtls/library/*.c)
for pair in arm64-v8a:aarch64 x86_64:x86_64; do
  abi=${pair%%:*}; triple=${pair##*:}
  out="$ROOT/app/src/main/jniLibs/$abi"; mkdir -p "$out"
  echo "building $abi"
  "$CLANG" --target=$triple-linux-android$API $CFLAGS -I "$SRC/mbedtls/include" -I "$SRC" \
    $SOURCES $MBED -pie -s -o "$out/libhactool.so"
done
cp "$SRC/LICENSE" "$ROOT/app/src/main/assets/hactool-LICENSE.txt"
echo done
