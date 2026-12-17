#!/usr/bin/env bash
# Build and run the host-side UI preview for source/ui.c.
#
# ui.c is compiled against stub 3DS headers (stub_include/) and a tiny software
# framebuffer (preview.c), so the citro2d layout can be inspected without
# booting the emulator. Requires python with pillow + ziglang:
#   python -m pip install pillow ziglang
#
# Usage:  bash tools/ui_preview/build.sh [scenario] [out_dir]
set -e
cd "$(dirname "$0")"
ROOT=../..

export ZIG_GLOBAL_CACHE_DIR="$(pwd)/.zig-global"
export ZIG_LOCAL_CACHE_DIR="$(pwd)/.zig-cache"

SCENARIO="${1:-}"
OUT_DIR="${2:-}"
if [ -z "$OUT_DIR" ]; then
  OUT_DIR="out"
fi
VERSION="$(git -C "$ROOT" describe --tags --always --dirty 2>/dev/null || echo dev)"

python -m ziglang cc -std=gnu11 -O2 \
  -DMUSE_BUILD_VERSION="\"$VERSION\"" \
  -I stub_include -I "$ROOT/include" -I "$ROOT/third_party/qrcode/src" \
  "$ROOT/source/ui.c" "$ROOT/third_party/qrcode/src/qrcode.c" preview.c \
  -o preview.exe -lm

if [ -x ./preview.exe ]; then
  ./preview.exe "$SCENARIO" "$OUT_DIR"
else
  ./preview "$SCENARIO" "$OUT_DIR"
fi
python to_png.py "$SCENARIO" "$OUT_DIR"
