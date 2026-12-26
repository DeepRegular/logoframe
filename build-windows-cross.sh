#!/usr/bin/env bash
# Linux 上で 64bit Windows 用の logoframe.exe を作る（AviSynth 入力のみ）。
# clang / lld と、cargo-xwin（または xwin）が展開した MSVC SDK を使う。
#   ./build-windows-cross.sh        別の場所の SDK は XWIN=<フォルダ> で指定
set -euo pipefail
cd "$(dirname "$0")"
XWIN="${XWIN:-$HOME/.cache/cargo-xwin/xwin}"
OBJ="$(mktemp -d "$PWD/obj.XXXXXX")"
trap 'rm -rf "$OBJ"' EXIT
mkdir -p bin/x64
clang --driver-mode=cl --target=x86_64-pc-windows-msvc -fuse-ld=lld \
  /nologo /TP /std:c++14 /O2 /MT /EHsc /W3 /utf-8 \
  -Wno-deprecated-declarations -Wno-writable-strings \
  /DNDEBUG /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /DHAVE_AVISYNTH=1 /DHAVE_DTVINDEX=0 \
  /Isrc /Iextras /Iavisynth \
  /imsvc "$XWIN/crt/include" /imsvc "$XWIN/sdk/include/ucrt" \
  /imsvc "$XWIN/sdk/include/um" /imsvc "$XWIN/sdk/include/shared" \
  src/logoframe.c src/logo_generator.cpp src/logoframe_det.c \
  src/logoframe_mul.c src/logoframe_fast.c src/parallel.cpp \
  "/Fo$OBJ/" /Febin/x64/logoframe.exe \
  /link "/libpath:$XWIN/crt/lib/x86_64" "/libpath:$XWIN/sdk/lib/ucrt/x86_64" \
  "/libpath:$XWIN/sdk/lib/um/x86_64" oldnames.lib
