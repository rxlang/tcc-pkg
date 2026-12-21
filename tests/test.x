# @rxlang/tcc 端到端测试（import 已安装的包）
import tcc
import ffi

assert tcc.version().startswith("tcc bridge")

# ---- 单值（兼容） ----
assert tcc.eval("6*7") == 42.0
assert tcc.eval("1.5*3.0+0.5") == 5.0

i64src = "long long sum(long long* a,int n){ long long s=0; for(int i=0;i<n;i++) s+=a[i]; return s; }"
assert tcc.call_i64(i64src, "sum", [1,2,3,4,5]) == 15
assert tcc.call_i64(i64src, "sum", []) == 0

f64src = "double poly(double* a,int n){ double x=a[0]; return ((x*3.0+2.0)*x-5.0)*x+7.0; }"
assert tcc.call_f64(f64src, "poly", [2.0]) == 29.0
assert tcc.call_i64(i64src, "sum", [10,20]) == 30

# ---- 多输出 / 结果落地 ----
# C 函数：void fn(long long* a,int n,long long* out,int* on)，用 x_out_i64 输出多个值
msrc = """
void divide(long long* a,int n,long long* out,int* on){
    x_out_i64(a[0]/a[1]);
    x_out_i64(a[0]%a[1]);
    x_out_i64(a[0]*a[1]);
}
"""
assert tcc.emit_i64(msrc, "divide", [17,5]) == [3,2,85]
assert tcc.call_multi(msrc, "divide", [20,6], "i64") == [3,2,120]

fsrc = "void stats(double* a,int n,double* out,int* on){ x_out_f64(a[0]+a[1]); x_out_f64(a[0]*a[1]); }"
assert tcc.emit_f64(fsrc, "stats", [6.0,4.0]) == [10.0,24.0]

# ---- define 全局宏 ----
assert tcc.define("SCALE", "10") == "ok: SCALE=10"
ssrc = "void scaled(long long* a,int n,long long* out,int* on){ x_out_i64(a[0]*SCALE); }"
assert tcc.emit_i64(ssrc, "scaled", [7]) == [70]

# ---- 错误可捕获 ----
got = false
try:
    tcc.call_i64(i64src, "no_such_symbol", [1])
except RuntimeError as e:
    got = true
assert got

tcc.clear_cache()
assert tcc.call_i64(i64src, "sum", [1,2]) == 3

print("tcc package OK")