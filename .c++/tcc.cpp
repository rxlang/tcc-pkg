// tcc.cpp - x-lang 原生包 @rxlang/tcc 的薄包装层
//
// 用 libtcc 在运行时把 C 源码编译成机器码并直接调用，向 x 脚本导出：
//   tcc.version()                      版本信息
//   tcc.eval(expr)                     编译 `double __eval(){return (expr);}` 并求值
//   tcc.call_i64(src, fn, args)        编译 `long long fn(long long* a,int n)` 并调用
//   tcc.call_f64(src, fn, args)        编译 `double fn(double* a,int n)` 并调用
//   tcc.clear_cache()                  清空编译缓存（释放常驻代码段需进程重启）
//
// libtcc.so 不在链接期依赖：桥接层用 dlopen 从包内 assets/<arch>/ 加载，dlsym 解析符号。
// 这样遵循 LGPL 动态链接要求，且按平台选对应运行时：桥接 .so 在 c++/<arch>/，
// 从路径中提取 <arch>，定位 assets/<arch>/libtcc.so 与 assets/<arch>/tccdata/。
// libtcc1.a 与系统头文件经 tcc_set_lib_path / tcc_add_include_path 指定。

#include "abi2.h"          // x-lang 注入（ABI_DIR）
#include <dlfcn.h>
#include <libgen.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <utility>
#include <cstdio>

namespace {

// ---- libtcc 动态符号 ----------------------------------------------------
typedef void*          (*TCCNew)();
typedef void           (*TCCDelete)(void*);
typedef void           (*TCCSetOutputType)(void*, int);
typedef int            (*TCCCompileString)(void*, const char*);
typedef int            (*TCCRelocate)(void*, int);
typedef void*          (*TCCGetSymbol)(void*, const char*);
typedef void           (*TCCSetLibPath)(void*, const char*);
typedef int            (*TCCAddSymbol)(void*, const char*, const void*);
typedef int            (*TCCAddIncludePath)(void*, const char*);

struct TccApi {
    void* h = nullptr;
    TCCNew new_ = nullptr; TCCDelete del = nullptr;
    TCCSetOutputType setOut = nullptr; TCCCompileString compile = nullptr;
    TCCRelocate relocate = nullptr; TCCGetSymbol getSym = nullptr;
    TCCSetLibPath setLib = nullptr; TCCAddSymbol addSym = nullptr;
    TCCAddIncludePath addInc = nullptr;
    std::string err;
};

// 自身 .so 的完整路径
static std::string selfPath() {
    Dl_info info{};
    if (dladdr((void*)&selfPath, &info) && info.dli_fname)
        return std::string(info.dli_fname);
    return "";
}

// 平台 assets 目录：优先 assets/<arch>/（安装布局 c++/<arch>/tcc.so），
// 兼容旧布局 assets/（桥接 .so 与 assets 在模块根的相对位置）。
// 返回 {libtcc.so 路径, tccdata 路径}。
static std::pair<std::string, std::string> assetPaths() {
    std::string self = selfPath();
    std::string dir = ".";
    if (!self.empty()) {
        char buf[PATH_MAX];
        snprintf(buf, sizeof buf, "%s", self.c_str());
        dir = dirname(buf);   // .../c++/<arch>
    }
    // 提取 <arch>：c++/<arch> 的最后一段
    std::string arch;
    {
        char buf[PATH_MAX];
        snprintf(buf, sizeof buf, "%s", dir.c_str());
        arch = basename(buf);
    }
    struct stat st{};
    // 布局 A（安装）：dir=c++/<arch>，assets 在模块根 → dir/../../assets/<arch>
    std::string baseA = dir + "/../../assets";
    std::string soA = baseA + "/" + arch + "/libtcc.so";
    std::string dataA = baseA + "/" + arch + "/tccdata";
    if (::stat(soA.c_str(), &st) == 0) return {soA, dataA};
    // 布局 A'（安装，旧单平台 assets 无 arch 子目录）
    std::string soA2 = baseA + "/libtcc.so";
    if (::stat(soA2.c_str(), &st) == 0) return {soA2, baseA + "/tccdata"};
    // 布局 B（开发）：dir=.c++/<arch>，assets 在项目根 → dir/../../assets/<arch>
    std::string baseB = dir + "/../../assets";
    std::string soB = baseB + "/" + arch + "/libtcc.so";
    if (::stat(soB.c_str(), &st) == 0) return {soB, baseB + "/" + arch + "/tccdata"};
    std::string soB2 = baseB + "/libtcc.so";
    if (::stat(soB2.c_str(), &st) == 0) return {soB2, baseB + "/tccdata"};
    // 兜底：dir/assets/<arch>
    std::string soC = dir + "/assets/" + arch + "/libtcc.so";
    if (::stat(soC.c_str(), &st) == 0) return {soC, dir + "/assets/" + arch + "/tccdata"};
    return {dir + "/assets/libtcc.so", dir + "/assets/tccdata"};
}

TccApi& tccApi() {
    static TccApi api;
    if (api.h || !api.err.empty()) return api;
    std::string so = assetPaths().first;
    api.h = dlopen(so.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (!api.h) {
        // 最后退回系统 libtcc
        api.h = dlopen("libtcc.so", RTLD_NOW | RTLD_GLOBAL);
    }
    if (!api.h) { api.err = std::string("dlopen libtcc 失败: ") + (dlerror() ? dlerror() : "?"); return api; }
    auto sym = [&](const char* n) { return dlsym(api.h, n); };
    api.new_    = (TCCNew)sym("tcc_new");
    api.del     = (TCCDelete)sym("tcc_delete");
    api.setOut  = (TCCSetOutputType)sym("tcc_set_output_type");
    api.compile = (TCCCompileString)sym("tcc_compile_string");
    api.relocate= (TCCRelocate)sym("tcc_relocate");
    api.getSym  = (TCCGetSymbol)sym("tcc_get_symbol");
    api.setLib  = (TCCSetLibPath)sym("tcc_set_lib_path");
    api.addSym  = (TCCAddSymbol)sym("tcc_add_symbol");
    api.addInc  = (TCCAddIncludePath)sym("tcc_add_include_path");
    if (!api.new_ || !api.compile || !api.relocate || !api.getSym) {
        api.err = "libtcc 缺少必需符号";
    }
    return api;
}

std::string moduleDir() {
    Dl_info info{};
    if (dladdr((void*)&moduleDir, &info) && info.dli_fname) {
        char buf[PATH_MAX];
        snprintf(buf, sizeof buf, "%s", info.dli_fname);
        return dirname(buf);
    }
    return ".";
}

// 编译单元常驻：故意不 tcc_delete（代码段要一直有效）。
// key = 源码 + 符号名，重复调用命中缓存。
struct Compiled { void* fn; };
static std::vector<void*> g_states;
static std::unordered_map<std::string, Compiled> g_cache;

void* compileOrGet(const std::string& src, const std::string& fnname, bool f64, std::string& err) {
    std::string key = (f64 ? "f:" : "i:") + src + "|" + fnname;
    auto it = g_cache.find(key);
    if (it != g_cache.end()) return it->second.fn;
    TccApi& api = tccApi();
    if (!api.h) { err = api.err; return nullptr; }
    void* s = api.new_();
    if (!s) { err = "tcc_new 失败"; return nullptr; }
    // 自包含 tccdata（libtcc1.a + 头文件），按平台定位
    std::string data = assetPaths().second;
    struct stat st{};
    if (::stat(data.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
        if (api.setLib) api.setLib(s, data.c_str());
        if (api.addInc) api.addInc(s, (data + "/include").c_str());
    }
    api.setOut(s, 2 /* TCC_OUTPUT_MEMORY */);
    if (api.compile(s, src.c_str()) < 0) { if (api.del) api.del(s); err = "C 源码编译失败"; return nullptr; }
    if (api.relocate(s, 1 /* TCC_RELOCATE_AUTO */) < 0) { if (api.del) api.del(s); err = "重定位失败"; return nullptr; }
    void* fn = api.getSym(s, fnname.c_str());
    if (!fn) { if (api.del) api.del(s); err = "找不到符号 '" + fnname + "'"; return nullptr; }
    g_states.push_back(s);   // 常驻
    g_cache[key] = Compiled{fn};
    return fn;
}

// ---- 导出的普通 C++ 函数 ------------------------------------------------
std::string version() {
    TccApi& api = tccApi();
    if (!api.h) return std::string("tcc bridge 1.1.0 (libtcc 未加载: ") + api.err + ")";
    return "tcc bridge 1.1.0 (libtcc mob 0.9.28rc, via dlopen)";
}

double eval(LaxVM* vm, std::string expr) {
    std::string src = "double __eval(){ return (double)(" + expr + "); }";
    std::string err;
    void* fn = compileOrGet(src, "__eval", true, err);
    if (!fn) { lax_raise(vm, "RuntimeError", err.c_str()); return 0.0; }
    return ((double (*)())fn)();
}

int64_t call_i64(LaxVM* vm, std::string src, std::string fnname, LaxValue* argsv) {
    std::string err;
    void* fn = compileOrGet(src, fnname, false, err);
    if (!fn) { lax_raise(vm, "RuntimeError", err.c_str()); return 0; }
    int n = argsv ? lax_list_len(argsv) : 0;
    std::vector<long long> args((size_t)n);
    for (int i = 0; i < n; i++) {
        LaxValue* v = lax_list_get(argsv, i);
        args[i] = (long long)lax_value_as_int(v);
        lax_value_release(v);
    }
    return ((long long (*)(long long*, int))fn)(args.data(), n);
}

double call_f64(LaxVM* vm, std::string src, std::string fnname, LaxValue* argsv) {
    std::string err;
    void* fn = compileOrGet(src, fnname, true, err);
    if (!fn) { lax_raise(vm, "RuntimeError", err.c_str()); return 0.0; }
    int n = argsv ? lax_list_len(argsv) : 0;
    std::vector<double> args((size_t)n);
    for (int i = 0; i < n; i++) {
        LaxValue* v = lax_list_get(argsv, i);
        args[i] = lax_value_as_float(v);
        lax_value_release(v);
    }
    return ((double (*)(double*, int))fn)(args.data(), n);
}

void clear_cache() { g_cache.clear(); }

} // namespace

extern "C" void lax_extension_register(LaxVM* vm) {
    XEN_EXPORT_FN("tcc", version)
    XEN_EXPORT_FN("tcc", eval)
    XEN_EXPORT_FN("tcc", call_i64)
    XEN_EXPORT_FN("tcc", call_f64)
    XEN_EXPORT_FN("tcc", clear_cache)
}
