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

# ---- output_file + ffi 闭环测试（TCC 编译 ABI2 .so，ffi 加载调用）----
# 从 x-lang 源码复制 abi.h 供 TCC include（CI 环境在 /tmp/x-lang-src）
XLANG_SRC="${XLANG_SRC:-/tmp/x-lang-src}"
ABI_H=""
for cand in "$XLANG_SRC/src/abi.h" "$ROOT/../x-lang/src/abi.h" "$ROOT/abi.h"; do
    [ -f "$cand" ] && { ABI_H="$cand"; break; }
done
if [ -n "$ABI_H" ]; then
    cp "$ABI_H" "$WORK/proj/abi_for_tcc.h"
    cat > "$WORK/proj/test_ffi.x" <<'EOF'
import tcc
import ffi
code = r'''
#include "abi_for_tcc.h"
LaxApi* lax_api = 0;
void lax_set_api(LaxApi* api) { lax_api = api; }
static LaxValue* triple(LaxVM* vm, LaxValue** args, int argc, void* ud) {
    return lax_value_int(lax_value_as_int(args[0]) * 3);
}
void lax_extension_register(LaxVM* vm) {
    lax_register_function(vm, "tccplug", "triple", triple, 0);
}
'''
tcc.add_include(".")
tcc.output_file(code, "tcc_plug.so")
lib = ffi.load("tcc_plug.so")
assert lib.triple(7) == 21
assert lib.triple(100) == 300
print("tcc->ffi bridge OK")
EOF
    (cd "$WORK/proj" && "$XEN" run test_ffi.x)
else
    echo "跳过 ffi 闭环测试（未找到 abi.h）"
fi
