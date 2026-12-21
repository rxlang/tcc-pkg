#!/bin/sh
# TCC 包端到端测试：pack → install（独立 X_HOME）→ import → 运行断言
# 用法: XEN=/path/to/xen sh tests/test_e2e.sh
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
XEN="${XEN:-$ROOT/../x-lang/build/native/xen}"
[ -x "$XEN" ] || { echo "找不到 xen: $XEN" >&2; exit 1; }

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
export X_HOME="$WORK/xhome"
mkdir -p "$X_HOME" "$WORK/proj"

cd "$ROOT"
# 用与 CI 相同的单平台打包脚本（x86_64 本机实跑）
bash scripts/pack_platform.sh x86_64 "$WORK/tcc.xe" "$XEN" >/dev/null
cd "$WORK/proj"
"$XEN" install "$WORK/tcc.xe" >/dev/null
"$XEN" run "$ROOT/tests/test.x"
