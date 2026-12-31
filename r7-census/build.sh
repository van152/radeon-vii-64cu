#!/bin/sh
set -eu
umask 077
cd "$(dirname "$0")"
: "${PREFIX:?set PREFIX to the extracted portable/usr directory}"
test "$(id -u)" != 0
CCGPU="$PREFIX/lib/llvm-22/bin/clang"
LLD="$PREFIX/lib/llvm-22/bin/ld.lld"
LIB="$PREFIX/lib/x86_64-linux-gnu"
case "$#:${1-}" in
    0:)     gcc -O2 -Wall -Werror topology_drm.c -o drm; for p in simd fp matrix; do sh build.sh "$p"; done; exit 0 ;;
    1:fp)   name=fp_census; set -- -DR7_FMA ;;
    1:matrix) name=matrix_census; set -- -DR7_MATRIX ;;
    1:simd) name=simd_census; set -- -DR7_SIMD ;;
    *)      echo "Usage: sh build.sh [fp|matrix|simd]" >&2; exit 2 ;;
esac
"$CCGPU" -target amdgcn-amd-amdhsa -mcpu=gfx906 -O2 -ffreestanding -nogpulib -Werror -c "$name.c" -o "$name.o"
"$LLD" -shared "$name.o" -o "$name.hsaco"
gcc -std=gnu11 -O2 -fno-strict-aliasing -Wall -Werror "$@" -I"$PREFIX/include" -L"$LIB" -Wl,-rpath-link,"$LIB" host.c -lhsa-runtime64 -o "$name"
sha256sum "$name.hsaco" "$name"
