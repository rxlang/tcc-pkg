# @rxlang/tcc 示例：运行时把 C 源码编译成机器码
import tcc

print(tcc.version())

# eval：编译一个表达式并求值
print(tcc.eval("6 * 7"))

# call_i64：编译 `long long fn(long long* a, int n)` 形式的 C 函数
src = """
long long sum(long long* a, int n) {
    long long s = 0;
    for (int i = 0; i < n; i++) s += a[i];
    return s;
}
"""
print(tcc.call_i64(src, "sum", [1, 2, 3, 4, 5]))

# call_f64：double 版
fsrc = """
double poly(double* a, int n) {
    double x = a[0];
    return ((x*3.0+2.0)*x-5.0)*x+7.0;
}
"""
print(tcc.call_f64(fsrc, "poly", [2.0]))
