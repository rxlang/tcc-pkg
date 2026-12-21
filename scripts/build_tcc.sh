#!/usr/bin/env bash
# 从 TCC mob 分支源码构建三平台运行时，生成 assets/<arch>/{libtcc.so,tccdata/}
#
# 参考 Termux 的 packages/tcc/build.sh 做法：
#   - 源码用 repo.or.cz/tinycc.git 的 mob 分支（Termux 固定的 commit）
#   - --targetos=Termux --cpu=<arch> 适配 Android/bionic
#   - c2str.exe 是 host 工具，必须用 host gcc 单独生成（否则被交叉编译器污染）
#   - libtcc1.a 用 <arch>-libtcc1-usegcc=yes 走 clang 而非 TCC 自举
#   - bionic 无独立 libpthread（已并入 libc），链接去掉 -lpthread
#
# 用法：bash scripts/build_tcc.sh [NDK_DIR]
#   NDK_DIR 默认 /tmp/android-ndk-r27c；x86_64 用系统 gcc 无需 NDK。
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
NDK="${1:-/tmp/android-ndk-r27c}"
MOB_COMMIT="0f004a0883c640528d69a006706f867d56c809e5"  # Termux 固定的 mob commit
WORK="/tmp/tcc-pkg-build-$$"
OUT="$ROOT/assets"

build_one() {
    local arch="$1" cc ar extra_conf
    local src="$WORK/src-$arch"
    cp -r "$WORK/tcc-mob" "$src"
    (cd "$src" && make distclean >/dev/null 2>&1 || true; rm -f c2str.exe tccdefs_.h)
    if [ "$arch" = "x86_64" ]; then
        cc=gcc; ar=ar
        extra_conf=(--disable-static --extra-cflags="-fPIC -O2")
    else
        local triplet
        case "$arch" in
            aarch64-bionic) triplet=aarch64-linux-android29-clang; tcarch=arm64 ;;
            armv7-bionic)   triplet=armv7a-linux-androideabi29-clang; tcarch=arm ;;
        esac
        cc="$TC/$triplet"; ar="$TC/llvm-ar"
        extra_conf=(--disable-static --extra-cflags="-fPIC -O2"
                    --targetos=Termux --cpu="$([ "$arch" = aarch64-bionic ] && echo aarch64 || echo arm)"
                    --cc="$cc" --ar="$ar"
                    --sysroot="$TC/../sysroot/usr"
                    --tcc-switches="-D__ANDROID_MIN_SDK_VERSION__=29")
    fi

    echo "[$arch] configure"
    (cd "$src" && ./configure "${extra_conf[@]}" >"$WORK/conf-$arch.log" 2>&1) || {
        tail -20 "$WORK/conf-$arch.log"; return 1; }

    # host 工具：必须用本机 gcc
    (cd "$src" && gcc -DC2STR conftest.c -o c2str.exe && ./c2str.exe include/tccdefs.h tccdefs_.h)

    echo "[$arch] build libtcc.so"
    local libs="-lm -ldl"
    [ "$arch" = "x86_64" ] && libs="-lm -ldl -lpthread"
    (cd "$src" && make libtcc.so CC="$cc" LIBS="$libs" -j"$(nproc)" >"$WORK/so-$arch.log" 2>&1) || {
        tail -20 "$WORK/so-$arch.log"; return 1; }

    echo "[$arch] build libtcc1.a"
    local usearch usegcc_flag=""
    case "$arch" in
        x86_64)         usearch=x86_64 ;;
        aarch64-bionic) usearch=arm64 ;;
        armv7-bionic)   usearch=arm ;;
    esac
    if [ "$arch" = armv7-bionic ]; then
        # clang 内建 __atomic_is_lock_free 签名冲突：交叉编译时用内建实现
        (cd "$src" && python3 - <<'PY'
p='lib/stdatomic.c'
s=open(p).read()
s=s.replace('bool __atomic_is_lock_free(unsigned long size, const volatile void *ptr) __attribute__((alias("__tcc_atomic_is_lock_free")));',
            '// clang cross: use builtin (avoid signature conflict)')
open(p,'w').write(s)
PY
        )
    fi
    (cd "$src" && make libtcc1.a CC="$cc" AR="$ar" ${usearch}-libtcc1-usegcc=yes -j"$(nproc)" >"$WORK/lib-$arch.log" 2>&1) || {
        tail -20 "$WORK/lib-$arch.log"; return 1; }

    # 组装 assets/<arch>/
    mkdir -p "$OUT/$arch/tccdata/include"
    cp "$src/libtcc.so" "$OUT/$arch/libtcc.so"
    cp "$src/libtcc1.a" "$OUT/$arch/tccdata/libtcc1.a"
    cp "$src"/include/*.h "$OUT/$arch/tccdata/include/"
    echo "[$arch] OK -> $OUT/$arch"
}

echo "=== 获取 TCC mob 源码 (commit $MOB_COMMIT) ==="
rm -rf "$WORK" && mkdir -p "$WORK"
curl -sL --max-time 120 -o "$WORK/mob.tar.gz" \
    "https://github.com/TinyCC/tinycc/archive/${MOB_COMMIT}.tar.gz"
tar xzf "$WORK/mob.tar.gz" -C "$WORK"
mv "$WORK"/tinycc-* "$WORK/tcc-mob"

TC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
for a in x86_64 aarch64-bionic armv7-bionic; do build_one "$a"; done

echo "=== 全部完成 ==="
find "$OUT" -name libtcc.so -exec file {} \;
