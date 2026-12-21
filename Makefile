# @rxlang/tcc 原生包 - x-lang 自定义 Makefile（EXTENSION.md §8）
#
# xen pack 对每个目标架构调用 `make -C <本目录> -f Makefile`，传入：
#   CXX / CXXFLAGS / OUT / ABI_DIR / SRC
#
# 桥接层 .c++/tcc.cpp 自带 lax_extension_register + XEN_EXPORT_FN，
# 忽略 SRC（不需要 xen 的自动导出桩）。编译期不链接 libtcc：桥接层运行时
# 用 dlopen 从包内 assets/ 加载 libtcc.so（LGPL 动态链接，安装布局无关）。
# 因此这里只需把单个 .cpp 编成 .so，无额外库依赖。

CXX       ?= g++
CXXFLAGS  ?= -shared -fPIC -O2 -std=c++17
ABI_DIR   ?= abi
BRIDGE    := .c++/tcc.cpp
INC       := -I$(ABI_DIR)

.PHONY: all clean
all: $(OUT)

$(OUT):
	@mkdir -p $(dir $(OUT))
	$(CXX) $(CXXFLAGS) $(INC) $(BRIDGE) -ldl -o $@

clean:
	rm -rf .c++/x86_64 .c++/x86 .c++/aarch64 .c++/armv7 \
	       .c++/aarch64-bionic .c++/armv7-bionic
