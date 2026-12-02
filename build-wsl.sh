#!/usr/bin/env bash
# Full build (RAR/7z/ZIP extraction included) from Windows via WSL + clang >= 18.
# LLVM 13 (devkitPro) cannot build the C++ archive code; clang 21 can.
set -e
SRC="$(cd "$(dirname "$0")" && pwd)"
SDK="${PS5_PAYLOAD_SDK:?set PS5_PAYLOAD_SDK to the ps5-payload-sdk path (as seen from WSL)}"
LLVM="${LLVM_BINDIR:-/usr/lib/llvm-21/bin}"
WORK="$HOME/bfdosyahan-build"
mkdir -p "$WORK"
rsync -a --delete --exclude ui/node_modules --exclude build --exclude gen --exclude '*.elf' "$SRC/" "$WORK/"
cd "$WORK"
export PS5_PAYLOAD_SDK="$SDK" LLVM_BINDIR="$LLVM" PATH="$LLVM:$PATH"
make -j8 dosyahan HOST_IS_WINDOWS=1 LLVM_LLD="$LLVM/ld.lld"
cp dosyahan.elf "$SRC/dosyahan.elf"
ls -l "$SRC/dosyahan.elf"
