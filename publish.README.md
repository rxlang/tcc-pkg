# @rxlang/tcc

**Tiny C Compiler for x-lang** —— 在 x 脚本里把 C 源码即时编译成机器码并直接调用。一个轻量的运行时编译 / 插件生态包，基于 [Tiny C Compiler](https://bellard.org/tcc/) 的 **mob 分支**（0.9.28rc，与 Termux 同款）。

支持平台：`x86_64-linux`、`aarch64-bionic`（Termux/Android arm64）、`armv7-bionic`（Termux/Android arm）。安装时按当前平台自动选择对应运行时。

## 安装

```sh
xen add @rxlang/tcc
```

> `xen add` 从 registry 下载并安装包；`xen install <file.xe>` 用于安装本地 `.xe`。

## 在 x-lang 中使用

```x
import tcc

print(tcc.version())

# 编译表达式并求值
print(tcc.eval("6 * 7"))          # 42.0

# 编译一个 C 函数：long long sum(long long* a, int n)
src = """
long long sum(long long* a, int n) {
    long long s = 0;
    for (int i = 0; i < n; i++) s += a[i];
    return s;
}
"""
print(tcc.call_i64(src, "sum", [1, 2, 3, 4, 5]))   # 15

# double 版：double fn(double* a, int n)
fsrc = "double poly(double* a,int n){ double x=a[0]; return x*x+1.0; }"
print(tcc.call_f64(fsrc, "poly", [3.0]))            # 10.0
```

## API

| 函数 | 说明 |
|---|---|
| `tcc.version()` | 版本信息字符串 |
| `tcc.eval(expr)` | 编译 `double __eval(){ return (expr); }` 并求值，返回浮点数 |
| `tcc.call_i64(src, fn, args)` | 编译 C 函数 `long long fn(long long* a, int n)` 并以 `args`（列表）调用 |
| `tcc.call_f64(src, fn, args)` | 编译 C 函数 `double fn(double* a, int n)` 并以 `args` 调用 |
| `tcc.clear_cache()` | 清空编译缓存 |

- **约定签名**：`call_i64` / `call_f64` 要求 C 函数第一个参数是数值数组指针、第二个是元素个数。返回值分别是 `long long` / `double`。
- **缓存**：相同 `src + 函数名` 只编译一次；编译产物常驻内存（进程生命周期内有效）。
- **错误**：编译失败 / 找不到符号会抛 `RuntimeError`，可用 `try/except RuntimeError` 捕获。
- **头文件**：编译器自带常用标准头文件（`assets/tccdata/include/`），可直接写 `#include <stddef.h>` 等。

## 平台与实现

- 运行时按平台分发：每个平台的 `.xe` 内含该架构的 `libtcc.so` + `libtcc1.a` + 头文件，安装后桥接层自动定位，**无需系统安装 tcc**。
- 桥接层运行时 `dlopen` `libtcc.so`（LGPL 动态链接，合规），C++ STL 静态链接，bionic 产物只依赖 `libc/libm/libdl`，与 Termux 环境兼容。
- bionic 运行时用 Android NDK + TCC mob 分支交叉编译，configure 采用 Termux 同款参数（`--targetos=Termux --cpu=aarch64|arm`），与 Termux 的 `packages/tcc` 构建方式一致。
- 从源码重建运行时：`bash scripts/build_tcc.sh [NDK_DIR]`；编译桥接层：`bash scripts/build_bridge.sh`。

## 与 `ffi` 模块配合

x-lang 1.0 起内建 `ffi` 模块可在运行时加载任意 ABI2 `.so`。TCC 包负责"把 C 源码变机器码"，`ffi` 负责"加载现成 .so"，两者互补：

```x
import ffi
lib = ffi.load("./myplugin.so")   # 运行时 dlopen ABI2 扩展
```

## 许可

本包桥接层为 MIT；随包分发的 Tiny C Compiler 为 **LGPL-2.1**（动态链接 `libtcc.so`，符合 LGPL 要求）。详见 `LICENSE.tcc`。
