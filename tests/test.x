# @rxlang/tcc 端到端测试（import 已安装的包）
import tcc

assert tcc.version().startswith("tcc bridge")

assert tcc.eval("6*7") == 42.0
assert tcc.eval("1.5*3.0+0.5") == 5.0

i64src = "long long sum(long long* a,int n){ long long s=0; for(int i=0;i<n;i++) s+=a[i]; return s; }"
assert tcc.call_i64(i64src, "sum", [1,2,3,4,5]) == 15
assert tcc.call_i64(i64src, "sum", []) == 0

f64src = "double poly(double* a,int n){ double x=a[0]; return ((x*3.0+2.0)*x-5.0)*x+7.0; }"
assert tcc.call_f64(f64src, "poly", [2.0]) == 29.0

# 缓存：同一源码重复调用结果一致
assert tcc.call_i64(i64src, "sum", [10,20]) == 30

# 错误可捕获
got = false
try:
    tcc.call_i64(i64src, "no_such_symbol", [1])
except RuntimeError as e:
    got = true
assert got

tcc.clear_cache()
assert tcc.call_i64(i64src, "sum", [1,2]) == 3

print("tcc package OK")
