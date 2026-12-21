// tcc.cpp - x-lang 原生包 @rxlang/tcc 的薄包装层 (v1.2.0)
//
// 用 libtcc 在运行时把 C 源码编译成机器码并直接调用，向 x 脚本导出：
//   tcc.version()                              版本信息
//   tcc.eval(expr)                             编译 `double __eval(){return (expr);}` 并求值（单值）
//   tcc.call_i64(src, fn, args)                单值：long long fn(long long* a,int n)
//   tcc.call_f64(src, fn, args)                单值：double fn(double* a,int n)
//   tcc.call_multi(src, fn, args, kind)        多输出：见下，返回 list
//   tcc.emit_i64(src, fn, args)                多输出快捷（int list）
//   tcc.emit_f64(src, fn, args)                多输出快捷（float list）
//   tcc.add_include(path)                      添加头文件搜索路径（全局）
//   tcc.define(macro, value)                   定义宏（全局）
//   tcc.output_file(src, path)                 把 C 源码编译成 .so 文件（供 ffi.load 加载）
//   tcc.clear_cache()                          清空编译缓存
//
// 【多输出 / 结果落地机制】
// 多输出 C 函数约定签名：
//     void fn(long long* a, int n, long long* out, int* on)
//     void fn(double* a,     int n, double* out,     int* on)
// 桥接层在调用前分配输出缓冲区并把 *on 置 0；C 函数用助手宏 x_out_i64/x_out_f64
// 把结果写进 out 并递增 on：
//     x_out_i64(a[0] + a[1]);   // => out[(*on)++] = a[0] + a[1]
// 调用结束后桥接层按 *on 把 out[0..on) 转成 x list 返回。助手宏在编译前自动
// prepend 到源码，用户无需手写；参数名必须用 out / on（见 README）。
// 该方案纯靠参数传递，不注入函数符号、不依赖全局符号 relocation，稳定可靠。
//
// 【与 ffi 配合】
// tcc.output_file(code, "plugin.so") 用 TCC_OUTPUT_DLL 把 C 源码编译成 .so，
// 随后 ffi.load("plugin.so") 用 ABI2 入口加载。适用于纯 C 计算 .so 或自带
// lax_extension_register 的扩展（abion.h 的 lax_api 注入需额外处理，见 README）。
//
// libtcc.so 不在链接期依赖：桥接层用 dlopen 从包内 assets/<arch>/ 加载，dlsym 解析符号。
// 遵循 LGPL 动态链接；C++ STL 静态链接，bionic 产物只依赖 libc/libm/libdl。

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
#include <cstring>

namespace {

// ---- libtcc 动态符号 ----------------------------------------------------
typedef void*          (*TCCNew)();
typedef void           (*TCCDelete)(void*);
typedef void           (*TCCSetOutputType)(void*, int);
typedef int            (*TCCCompileString)(void*, const char*);
typedef int            (*TCCRelocate)(void*);
typedef void*          (*TCCGetSymbol)(void*, const char*);
typedef void           (*TCCSetLibPath)(void*, const char*);
typedef int            (*TCCAddSymbol)(void*, const char*, const void*);
typedef int            (*TCCAddIncludePath)(void*, const char*);
typedef int            (*TCCAddSysincludePath)(void*, const char*);
typedef void           (*TCCDefineSymbol)(void*, const char*, const char*);
typedef int            (*TCCOutputFile)(void*, const char*);

struct TccApi {
    void* h = nullptr;
    TCCNew new_ = nullptr; TCCDelete del = nullptr;
    TCCSetOutputType setOut = nullptr; TCCCompileString compile = nullptr;
    TCCRelocate relocate = nullptr; TCCGetSymbol getSym = nullptr;
    TCCSetLibPath setLib = nullptr; TCCAddSymbol addSym = nullptr;
    TCCAddIncludePath addInc = nullptr; TCCAddSysincludePath addSysInc = nullptr;
    TCCDefineSymbol defineSym = nullptr; TCCOutputFile outputFile = nullptr;
    std::string err;
};

// 前向声明：assetPaths 定义在下方，tccApi/configPaths 会用到
static std::pair<std::string, std::string> assetPaths();

TccApi& tccApi() {
    static TccApi api;
    if (api.h || !api.err.empty()) return api;
    std::string so = assetPaths().first;
    api.h = dlopen(so.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (!api.h) api.h = dlopen("libtcc.so", RTLD_NOW | RTLD_GLOBAL);
    if (!api.h) { api.err = std::string("dlopen libtcc 失败: ") + (dlerror() ? dlerror() : "?"); return api; }
    auto sym = [&](const char* n) { return dlsym(api.h, n); };
    api.new_       = (TCCNew)sym("tcc_new");
    api.del        = (TCCDelete)sym("tcc_delete");
    api.setOut     = (TCCSetOutputType)sym("tcc_set_output_type");
    api.compile    = (TCCCompileString)sym("tcc_compile_string");
    api.relocate   = (TCCRelocate)sym("tcc_relocate");
    api.getSym     = (TCCGetSymbol)sym("tcc_get_symbol");
    api.setLib     = (TCCSetLibPath)sym("tcc_set_lib_path");
    api.addSym     = (TCCAddSymbol)sym("tcc_add_symbol");
    api.addInc     = (TCCAddIncludePath)sym("tcc_add_include_path");
    api.addSysInc  = (TCCAddSysincludePath)sym("tcc_add_sysinclude_path");
    api.defineSym  = (TCCDefineSymbol)sym("tcc_define_symbol");
    api.outputFile = (TCCOutputFile)sym("tcc_output_file");
    if (!api.new_ || !api.compile || !api.relocate || !api.getSym) {
        api.err = "libtcc 缺少必需符号";
    }
    return api;
}

// 自身 .so 的完整路径
static std::string selfPath() {
    Dl_info info{};
    if (dladdr((void*)&selfPath, &info) && info.dli_fname)
        return std::string(info.dli_fname);
    return "";
}

// 平台 assets 目录。返回 {libtcc.so 路径, tccdata 路径}。
static std::pair<std::string, std::string> assetPaths() {
    std::string self = selfPath();
    std::string dir = ".";
    if (!self.empty()) {
        char buf[PATH_MAX];
        snprintf(buf, sizeof buf, "%s", self.c_str());
        dir = dirname(buf);
    }
    std::string arch;
    { char buf[PATH_MAX]; snprintf(buf, sizeof buf, "%s", dir.c_str()); arch = basename(buf); }
    struct stat st{};
    std::string baseA = dir + "/../../assets";
    std::string soA = baseA + "/" + arch + "/libtcc.so";
    if (::stat(soA.c_str(), &st) == 0) return {soA, baseA + "/" + arch + "/tccdata"};
    std::string soA2 = baseA + "/libtcc.so";
    if (::stat(soA2.c_str(), &st) == 0) return {soA2, baseA + "/tccdata"};
    std::string baseB = dir + "/../../assets";
    std::string soB = baseB + "/" + arch + "/libtcc.so";
    if (::stat(soB.c_str(), &st) == 0) return {soB, baseB + "/" + arch + "/tccdata"};
    std::string soB2 = baseB + "/libtcc.so";
    if (::stat(soB2.c_str(), &st) == 0) return {soB2, baseB + "/tccdata"};
    std::string soC = dir + "/assets/" + arch + "/libtcc.so";
    if (::stat(soC.c_str(), &st) == 0) return {soC, dir + "/assets/" + arch + "/tccdata"};
    return {dir + "/assets/libtcc.so", dir + "/assets/tccdata"};
}

// 编译前 prepend 的助手宏：x_out_* 写入调用方提供的 out / on 参数
static const char* OUT_HELPERS =
  "#ifndef X_OUT_LIMIT\n#define X_OUT_LIMIT 512\n#endif\n"
  "#define x_out_i64(v) (out[(*on) < X_OUT_LIMIT ? (*on)++ : (*on)] = (long long)(v))\n"
  "#define x_out_f64(v) (out[(*on) < X_OUT_LIMIT ? (*on)++ : (*on)] = (double)(v))\n"
  "#define x_out_int(v) x_out_i64(v)\n";

// 全局头文件路径 / 宏（对每个新编译单元生效）
static std::vector<std::string> g_incPaths;
static std::vector<std::pair<std::string,std::string>> g_defines;

// 编译单元常驻：故意不 tcc_delete（代码段要一直有效）。
struct Compiled { void* fn; };
static std::vector<void*> g_states;
static std::unordered_map<std::string, Compiled> g_cache;

// 配置 lib path / include / 宏（在 set_output_type 之前）
static void configPaths(void* s) {
    TccApi& api = tccApi();
    std::string data = assetPaths().second;
    struct stat st{};
    if (::stat(data.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
        if (api.setLib) api.setLib(s, data.c_str());
        if (api.addInc) api.addInc(s, (data + "/include").c_str());
    }
    for (auto& p : g_incPaths) if (api.addInc) api.addInc(s, p.c_str());
    for (auto& d : g_defines) if (api.defineSym) api.defineSym(s, d.first.c_str(), d.second.c_str());
}

void* compileOrGet(const std::string& src, const std::string& fnname, bool f64, std::string& err) {
    std::string key = (f64 ? "f:" : "i:") + src + "|" + fnname;
    auto it = g_cache.find(key);
    if (it != g_cache.end()) return it->second.fn;
    TccApi& api = tccApi();
    if (!api.h) { err = api.err; return nullptr; }
    void* s = api.new_();
    if (!s) { err = "tcc_new 失败"; return nullptr; }
    configPaths(s);
    api.setOut(s, 1 /* TCC_OUTPUT_MEMORY */);
    std::string full = std::string(OUT_HELPERS) + "\n" + src;
    if (api.compile(s, full.c_str()) < 0) { if (api.del) api.del(s); err = "C 源码编译失败"; return nullptr; }
    if (api.relocate(s) < 0) { if (api.del) api.del(s); err = "重定位失败"; return nullptr; }
    void* fn = api.getSym(s, fnname.c_str());
    if (!fn) { if (api.del) api.del(s); err = "找不到符号 '" + fnname + "'"; return nullptr; }
    g_states.push_back(s);
    g_cache[key] = Compiled{fn};
    return fn;
}

// 把输出数组转成 x list
static const int OUT_LIMIT = 512;
LaxValue* outToList(bool f64, long long* oi, double* of, int n) {
    LaxValue* list = lax_value_list();
    if (n > OUT_LIMIT) n = OUT_LIMIT;
    if (f64) for (int i = 0; i < n; i++) lax_list_append(list, lax_value_float(of[i]));
    else     for (int i = 0; i < n; i++) lax_list_append(list, lax_value_int(oi[i]));
    return list;
}

// ---- 导出的普通 C++ 函数 ------------------------------------------------
std::string version() {
    TccApi& api = tccApi();
    if (!api.h) return std::string("tcc bridge 1.2.0 (libtcc 未加载: ") + api.err + ")";
    return "tcc bridge 1.2.0 (libtcc mob 0.9.28rc, multi-output + ffi bridge)";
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

// 多输出核心：void fn(T* a,int n,T* out,int* on)
LaxValue* call_multi(LaxVM* vm, std::string src, std::string fnname, LaxValue* argsv, std::string kind) {
    bool f64 = (kind == "f64" || kind == "float");
    std::string err;
    void* fn = compileOrGet(src, fnname, f64, err);
    if (!fn) { lax_raise(vm, "RuntimeError", err.c_str()); return lax_value_list(); }
    int n = argsv ? lax_list_len(argsv) : 0;
    long long oi[OUT_LIMIT]; double of[OUT_LIMIT]; int on = 0;
    if (f64) {
        std::vector<double> args((size_t)n);
        for (int i = 0; i < n; i++) { LaxValue* v = lax_list_get(argsv, i); args[i] = lax_value_as_float(v); lax_value_release(v); }
        ((void (*)(double*, int, double*, int*))fn)(args.data(), n, of, &on);
    } else {
        std::vector<long long> args((size_t)n);
        for (int i = 0; i < n; i++) { LaxValue* v = lax_list_get(argsv, i); args[i] = (long long)lax_value_as_int(v); lax_value_release(v); }
        ((void (*)(long long*, int, long long*, int*))fn)(args.data(), n, oi, &on);
    }
    return outToList(f64, oi, of, on);
}

LaxValue* emit_i64(LaxVM* vm, std::string src, std::string fnname, LaxValue* argsv) {
    return call_multi(vm, src, fnname, argsv, "i64");
}
LaxValue* emit_f64(LaxVM* vm, std::string src, std::string fnname, LaxValue* argsv) {
    return call_multi(vm, src, fnname, argsv, "f64");
}

std::string add_include(std::string path) {
    g_incPaths.push_back(path);
    return "ok: " + path;
}
std::string define(std::string macro, std::string value) {
    g_defines.push_back({macro, value});
    return "ok: " + macro + "=" + value;
}

// TCC 生成的 .so 缺少 PT_GNU_STACK，loader 默认要求可执行栈，严格环境
// （CI 容器/SELinux）会拒绝 dlopen。这里把一个非必需的 GNU_EH_FRAME phdr
// 改写成 PT_GNU_STACK(RW, 无 X)，不增加 phdr 数量、不移动 section 表。
static void fixExecStack(const char* path) {
    FILE* f = fopen(path, "r+b");
    if (!f) return;
    unsigned char h[64];
    if (fread(h, 1, 64, f) != 64) { fclose(f); return; }
    if (h[0]!=0x7f || h[1]!='E' || h[2]!='L' || h[3]!='F' || h[4]!=2) { fclose(f); return; } // ELF64 LE
    unsigned e_phoff=0, e_phentsize=0, e_phnum=0;
    memcpy(&e_phoff, h+32, 2); memcpy(&e_phentsize, h+54, 2); memcpy(&e_phnum, h+56, 2);
    if (!e_phoff || e_phentsize < 56) { fclose(f); return; }
    for (unsigned i=0;i<e_phnum;i++) {
        unsigned char ph[56];
        if (fseek(f, e_phoff+i*e_phentsize, SEEK_SET)!=0) break;
        if (fread(ph,1,56,f)!=56) break;
        unsigned type=0; memcpy(&type, ph, 4);
        if (type==0x6474e551) { fclose(f); return; }  // 已有 GNU_STACK
        if (type==0x6474e550) {  // GNU_EH_FRAME -> GNU_STACK
            unsigned char np[56]; memset(np,0,56);
            unsigned t=0x6474e551, fl=6;  // PF_R|PF_W
            memcpy(np,&t,4); memcpy(np+4,&fl,4);
            fseek(f, e_phoff+i*e_phentsize, SEEK_SET);
            fwrite(np,1,56,f);
            break;
        }
    }
    fclose(f);
}

// 把 C 源码编译成 .so 文件（供 ffi.load 加载）
// TCC_OUTPUT_DLL 模式生成位置无关 .so，纯 C 函数（无宿主符号依赖）可被 ffi.load 加载。
std::string output_file(LaxVM* vm, std::string src, std::string path) {
    TccApi& api = tccApi();
    if (!api.h || !api.outputFile) { lax_raise(vm, "RuntimeError", api.err.empty() ? "libtcc 无 tcc_output_file" : api.err.c_str()); return ""; }
    void* s = api.new_();
    if (!s) { lax_raise(vm, "RuntimeError", "tcc_new 失败"); return ""; }
    configPaths(s);
    api.setOut(s, 4 /* TCC_OUTPUT_DLL */);
    std::string full = std::string(OUT_HELPERS) + "\n" + src;
    if (api.compile(s, full.c_str()) < 0) { if (api.del) api.del(s); lax_raise(vm, "RuntimeError", "C 源码编译失败"); return ""; }
    if (api.outputFile(s, path.c_str()) < 0) { if (api.del) api.del(s); lax_raise(vm, "RuntimeError", "写出 .so 失败"); return ""; }
    if (api.del) api.del(s);
    fixExecStack(path.c_str());
    struct stat st{};
    return (::stat(path.c_str(), &st) == 0) ? path : std::string("");
}

void clear_cache() { g_cache.clear(); }

} // namespace

extern "C" void lax_extension_register(LaxVM* vm) {
    XEN_EXPORT_FN("tcc", version)
    XEN_EXPORT_FN("tcc", eval)
    XEN_EXPORT_FN("tcc", call_i64)
    XEN_EXPORT_FN("tcc", call_f64)
    XEN_EXPORT_FN("tcc", call_multi)
    XEN_EXPORT_FN("tcc", emit_i64)
    XEN_EXPORT_FN("tcc", emit_f64)
    XEN_EXPORT_FN("tcc", add_include)
    XEN_EXPORT_FN("tcc", define)
    XEN_EXPORT_FN("tcc", output_file)
    XEN_EXPORT_FN("tcc", clear_cache)
}
