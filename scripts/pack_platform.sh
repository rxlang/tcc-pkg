#!/usr/bin/env bash
# 为单个平台打包 .xe：临时把 assets 裁剪到目标平台，pack 后清理。
# 单平台包的 assets 直接放 assets/ 根（libtcc.so + tccdata/），桥接层按
# "c++/<arch>/tcc.so → ../../assets/libtcc.so" 定位，无需 arch 子目录。
#
# 用法：bash scripts/pack_platform.sh <arch> <输出.xe> [xen路径]
#   arch: x86_64 | aarch64-bionic | armv7-bionic
#   前置：.c++/<arch>/tcc.so 已编译好（见 scripts/build_bridge.sh）
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${1:?缺少 arch}"
XEN="${3:-xen}"
# OUT 转成绝对路径（脚本内会 cd 到临时 staging 目录，相对路径会落到 staging 里被删）
case "$2" in
    /*) OUT="$2" ;;
    *)  OUT="$PWD/$2" ;;
esac

[ -d "$ROOT/assets/$ARCH" ] || { echo "无平台资产 assets/$ARCH" >&2; exit 1; }
[ -f "$ROOT/.c++/$ARCH/tcc.so" ] || { echo "无桥接 .so：.c++/$ARCH/tcc.so" >&2; exit 1; }

STAGE="/tmp/tcc-pkg-stage-$ARCH-$$"
rm -rf "$STAGE" && mkdir -p "$STAGE"
# 复制包骨架（排除 assets/.git/构建产物/其它平台桥接产物）
(cd "$ROOT" && tar cf - \
    --exclude=assets --exclude=.git --exclude='*.xe' --exclude=_x_ \
    --exclude='.c++/x86_64' --exclude='.c++/aarch64-bionic' --exclude='.c++/armv7-bionic' \
    .) | (cd "$STAGE" && tar xf -)
# 目标平台 assets 放到根目录
cp -r "$ROOT/assets/$ARCH/." "$STAGE/assets/"
# 目标平台桥接 .so
mkdir -p "$STAGE/.c++/$ARCH"
cp "$ROOT/.c++/$ARCH/tcc.so" "$STAGE/.c++/$ARCH/tcc.so"

mkdir -p "$(dirname "$OUT")"
(cd "$STAGE" && "$XEN" pack . --single-platform="$ARCH" -o "$OUT")
rm -rf "$STAGE"
