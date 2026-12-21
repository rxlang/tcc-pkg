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

# 编译表达式并求值（单值）
print(tcc.eval("6 * 7"))          # 42.0

# 单值函数：long long sum(long long* a, int n)
src = """
long long sum(long long* a, int n) {
    long long s = 0;
    for (int i = 0; i < n; i++) s += a[i];
    return s;
}
"""
print(tcc.call_i64(src, "sum", [1, 2, 3, 4, 5]))   # 15
```

## 多输出 / 结果落地

不只能 return 一个值。多输出 C 函数的签名固定为：

```c
void fn(long long* a, int n, long long* out, int* on)   // 整数版
void fn(double* a,     int n, double* out,     int* on) // 浮点版
```

用助手宏 `x_out_i64` / `x_out_f64` 把结果写进 `out`（自动递增 `on`）。参数名必须是 `out` 和 `on`，助手宏会自动注入源码，无需自己定义：

```x
import tcc

src = """
void divide(long long* a, int n, long long* out, int* on) {
    x_out_i64(a[0] / a[1]);   // 商
    x_out_i64(a[0] % a[1]);   // 余
    x_out_i64(a[0] * a[1]);   // 积
}
"""
print(tcc.emit_i64(src, "divide", [17, 5]))       # [3, 2, 85]
print(tcc.call_multi(src, "divide", [20, 6], "i64"))  # [3, 2, 120]
```

浮点多输出用 `x_out_f64` + `emit_f64`。单次最多 512 个输出（超出部分忽略，可用 `#define X_OUT_LIMIT` 前先 `tcc.define` 调整宏值，但桥接层上限固定 512）。

## 编译配置

```x
tcc.add_include("/path/to/headers")   # 添加头文件搜索路径（全局，对后续编译生效）
tcc.define("SCALE", "10")             # 定义全局宏（后续编译自动带上）
```

例如定义了 `SCALE` 后，C 代码里可直接用：`x_out_i64(a[0] * SCALE)`。

## 与 ffi 配合：把 C 源码编译成可加载的 .so

`tcc.output_file(code, path)` 用 `TCC_OUTPUT_DLL` 把 C 源码编译成真正的 `.so`，可被内建 `ffi` 模块运行时加载——TCC 负责"把 C 变成插件"，ffi 负责"加载插件"，形成闭环。

**纯 C 函数 .so**（导出普通符号，用 `ffi` 的 C-ABI 方式调用需签名匹配）：

```x
import tcc
code = "long long triple(long long x){ return x*3; }"
tcc.output_file(code, "/tmp/plugin.so")
```

**ABI2 扩展 .so**（推荐）：源码按 x-lang ABI 定义 `lax_set_api` + `lax_extension_register`，编译出的 `.so` 可被 `ffi.load` 直接加载并调用导出函数：

```x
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
tcc.add_include("/path/to/abi")     # 让 TCC 能 include abi.h
tcc.output_file(code, "/tmp/tcc_plug.so")
lib = ffi.load("/tmp/tcc_plug.so")
print(lib.triple(7))                 # 21
```

> 原理：宿主加载扩展时 dlsym 扩展的 `lax_set_api` 并注入 API 表指针，扩展用 `lax_api->*` 调用宿主能力。TCC 编译的 .so 自带这两个符号，无需宿主导出，因此能被正常加载。

## API 一览

| 函数 | 说明 |
|---|---|
| `tcc.version()` | 版本信息字符串 |
| `tcc.eval(expr)` | 编译 `double __eval(){ return (expr); }` 并求值，返回浮点数 |
| `tcc.call_i64(src, fn, args)` | 单值：`long long fn(long long* a, int n)` |
| `tcc.call_f64(src, fn, args)` | 单值：`double fn(double* a, int n)` |
| `tcc.call_multi(src, fn, args, kind)` | 多输出，返回 list；`kind` 为 `"i64"` / `"f64"` |
| `tcc.emit_i64(src, fn, args)` | 整数多输出快捷（等价于 kind=`i64`） |
| `tcc.emit_f64(src, fn, args)` | 浮点多输出快捷（等价于 kind=`f64`） |
| `tcc.add_include(path)` | 添加头文件搜索路径（全局） |
| `tcc.define(macro, value)` | 定义宏（全局） |
| `tcc.output_file(src, path)` | 编译 C 源码成 `.so` 文件（供 ffi 加载），返回路径 |
| `tcc.clear_cache()` | 清空编译缓存 |

- **缓存**：相同 `src + 函数名` 只编译一次；编译产物常驻内存（进程生命周期内有效）。
- **错误**：编译失败 / 找不到符号会抛 `RuntimeError`，可用 `try/except RuntimeError` 捕获。
- **头文件**：编译器自带常用标准头文件（`assets/tccdata/include/`），可直接写 `#include <stddef.h>` 等。

## 平台与实现

- 运行时按平台分发：每个平台的 `.xe` 内含该架构的 `libtcc.so` + `libtcc1.a` + 头文件，安装后桥接层自动定位，**无需系统安装 tcc**。
- 桥接层运行时 `dlopen` `libtcc.so`（LGPL 动态链接，合规），C++ STL 静态链接，bionic 产物只依赖 `libc/libm/libdl`，与 Termux 环境兼容。
- bionic 运行时用 Android NDK + TCC mob 分支交叉编译，configure 采用 Termux 同款参数（`--targetos=Termux --cpu=aarch64|arm`），与 Termux 的 `packages/tcc` 构建方式一致。
- 从源码重建运行时：`bash scripts/build_tcc.sh [NDK_DIR]`；编译桥接层：`bash scripts/build_bridge.sh`。

## 许可

本包桥接层为 MIT；随包分发的 Tiny C Compiler 为 **LGPL-2.1**（动态链接 `libtcc.so`，符合 LGPL 要求）。详见 `LICENSE.tcc`。
