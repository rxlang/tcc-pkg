#!/usr/bin/env bash
# 编译三平台桥接 .so → .c++/<arch>/tcc.so
# 桥接层运行时 dlopen libtcc.so，不链接 libtcc，故交叉编译只需 g++/clang++ + abi 头。
# 用法：bash scripts/build_bridge.sh [NDK_DIR] [x-lang源码目录]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
NDK="${1:-/tmp/android-ndk-r27c}"
XLANG="${2:-/workspace/x-lang}"
TC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
ABI="$ROOT/.abi-tmp"

mkdir -p "$ABI"
cp "$XLANG/src/abi.h" "$XLANG/src/abi2.h" "$ABI/"
SRC="$ROOT/.c++/tcc.cpp"

build() {
    local arch="$1" cxx extra=""
    case "$arch" in
        x86_64) cxx=g++; extra="-static-libstdc++" ;;
        aarch64-bionic)
            cxx="$TC/aarch64-linux-android29-clang++"
            extra="-static-libstdc++" ;;   # 静态链 STL，避免依赖 libc++_shared.so（包内不带）
        armv7-bionic)
            cxx="$TC/armv7a-linux-androideabi29-clang++"
            extra="-static-libstdc++" ;;
    esac
    mkdir -p "$ROOT/.c++/$arch"
    echo "[$arch] $cxx"
    "$cxx" -shared -fPIC -O2 -std=c++17 $extra -I"$ABI" "$SRC" -ldl -o "$ROOT/.c++/$arch/tcc.so"
    file "$ROOT/.c++/$arch/tcc.so"
}

build x86_64
build aarch64-bionic
build armv7-bionic
rm -rf "$ABI"
