#!/bin/sh
# 编译自包含的 libtcc.so + tccdata（libtcc1.a / 系统头文件）到 assets/。
# 当前支持架构：x86_64-linux（TCC 0.9.27 原生支持最成熟的平台）。
#
# 用法: sh scripts/build_tcc.sh
# 产出:
#   assets/libtcc.so          运行时 dlopen 的编译器核心
#   assets/tccdata/libtcc1.a  编译辅助库
#   assets/tccdata/include/   常用系统头文件
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${TMPDIR:-/tmp}/tcc-build-x86_64"
TCC_VER=0.9.27

echo "== 下载 TCC $TCC_VER 源码 =="
rm -rf "$WORK"
mkdir -p "$WORK"
cd "$WORK"
curl -fsSL --retry 3 -o tcc.tar.bz2 \
  "https://download.savannah.gnu.org/releases/tinycc/tcc-$TCC_VER.tar.bz2"
tar xjf tcc.tar.bz2
cd "tcc-$TCC_VER"

echo "== 编译 PIC 版 libtcc.so =="
./configure --disable-static --extra-cflags="-fPIC -O2" >/dev/null
make libtcc.so -j"$(nproc)" >/dev/null 2>&1

D="$ROOT/assets"
mkdir -p "$D/tccdata/include"
cp libtcc.so "$D/libtcc.so"

echo "== 收集 libtcc1.a 与头文件 =="
SYS_TCC=$(dirname "$(find /usr -name libtcc1.a 2>/dev/null | head -1)")
if [ -n "$SYS_TCC" ] && [ -f "$SYS_TCC/libtcc1.a" ]; then
  cp "$SYS_TCC/libtcc1.a" "$D/tccdata/libtcc1.a"
  cp -r "$SYS_TCC/include/." "$D/tccdata/include/" 2>/dev/null || true
else
  echo "警告: 未找到系统 libtcc1.a，请安装 tcc 包（apt install tcc）" >&2
fi

echo "完成: $D/libtcc.so ($(stat -c%s "$D/libtcc.so") bytes)"
