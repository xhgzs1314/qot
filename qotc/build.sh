#!/bin/bash
# qotc 的 POSIX 构建（对应 Windows 侧 qotc/build.bat）。
#
# 与 Windows 的差异（都是平台事实，不是妥协）：
#   * 运行时直接编 ot-asset/c/aot/qotrt_lib.cpp（Windows 侧是预编 qotrt.lib）；
#   * 没有 GUI 对象（Direct2D）：GUI 内建由 qotc/src/gui_stub_posix.cpp 出桩，
#     只为 S4 直译器可链接；`--emit=exe` 的 GUI 链接在 POSIX 不提供；
#   * 不 -static（ELF 静态不支持 dlopen，见 qot_cache.static_link_enabled）。
#
# 用法：bash qotc/build.sh [输出路径]      缺省 qotc/qotc
set -e
cd "$(dirname "$0")/.."

SRC="qotc/src/common.cpp qotc/src/native_types.cpp qotc/src/lexer.cpp qotc/src/ast.cpp qotc/src/parser.cpp \
qotc/src/builtins.cpp qotc/src/builtins_gen.cpp qotc/src/sema.cpp qotc/src/inliner.cpp \
qotc/src/macro.cpp qotc/src/proto.cpp qotc/src/astopt.cpp qotc/src/bytecode.cpp \
qotc/src/qtc.cpp qotc/src/lir.cpp qotc/src/lir2.cpp qotc/src/lir_passes.cpp \
qotc/src/pass_ssa.cpp qotc/src/pass_arena.cpp qotc/src/lower.cpp qotc/src/cgen.cpp \
qotc/src/cgen_flow.cpp qotc/src/cgen_fuse.cpp qotc/src/cgen_fast.cpp \
qotc/src/cgen_out.cpp qotc/src/native.cpp qotc/src/hash.cpp qotc/src/cli_main.cpp"

S4SRC="qotc/src/interp.cpp qotc/src/interp_dispatch_gen.cpp qotc/src/interp_cli.cpp"

OUT="${1:-qotc/qotc}"

# GUI 桩：从 interp_dispatch_gen.cpp 的声明块重生成（builtins 增减后自动跟上）
python3 qotc/tools/gen_gui_stub_posix.py

# TLS 客户端后端（ot-asset/c/aot/qot_tls.h）链接系统 OpenSSL。
# 缺头/缺库时明确失败，而不是让链接错误在最后一步才暴露。
# 不硬依赖 pkg-config（最小化镜像常没有）：先探头文件，再用 pkg-config 补
# 非标准安装前缀的 cflags/libs。
if [ ! -f /usr/include/openssl/ssl.h ] && [ ! -f /usr/local/include/openssl/ssl.h ]; then
    echo "[FAIL] 需要 openssl 开发包（Ubuntu/Debian: apt-get install -y libssl-dev；RHEL/Fedora: dnf install openssl-devel）"
    exit 1
fi
SSL_CFLAGS=""
SSL_LIBS="-lssl -lcrypto"
if command -v pkg-config >/dev/null 2>&1; then
    SSL_CFLAGS="$(pkg-config --cflags openssl 2>/dev/null || true)"
    SSL_LIBS="$(pkg-config --libs openssl 2>/dev/null || true)"
    if [ -z "$SSL_LIBS" ]; then
        SSL_LIBS="-lssl -lcrypto"
    fi
fi

g++ -std=c++17 -O2 -ffp-contract=off -Wall \
    -Iqotc/include -I. $SSL_CFLAGS \
    $SRC $S4SRC qotc/src/gui_stub_posix.cpp \
    ot-asset/c/aot/qotrt_lib.cpp \
    -o "$OUT" -lm -lpthread $SSL_LIBS

# --native 的运行时静态库（对位 Windows 的 qotrt/qotrt.lib）：打包进
# qotc/runtime/，`qotc build --native` 的 exeResolveRt 由此解析。
# 注：Linux 侧静态库只含运行时符号，OpenSSL 由最终链接显式带上（见上）。
mkdir -p qotc/runtime
g++ -std=c++17 -O2 -ffp-contract=off -Iqotc/include -I. $SSL_CFLAGS \
    -c ot-asset/c/aot/qotrt_lib.cpp -o /tmp/qotrt_lib_sysv.o
rm -f qotc/runtime/libqotrt.a
ar rcs qotc/runtime/libqotrt.a /tmp/qotrt_lib_sysv.o
rm -f /tmp/qotrt_lib_sysv.o

# P0：C++ AOT 后端用的 extern 运行时（C++ 链接，与生成的 `extern` 声明匹配）。
python3 qotc/tools/gen_runtime_decl.py
g++ -std=c++17 -O2 -ffp-contract=off -Iqotc/include -I. $SSL_CFLAGS \
    -DQOT_RT_CPP_LINKAGE=1 \
    -c ot-asset/c/aot/qotrt_lib.cpp -o /tmp/qotrt_lib_cpp.o
rm -f qotc/runtime/libqotrt_cpp.a
ar rcs qotc/runtime/libqotrt_cpp.a /tmp/qotrt_lib_cpp.o
rm -f /tmp/qotrt_lib_cpp.o

echo "[OK] $OUT"
echo "[OK] qotc/runtime/libqotrt.a"
echo "[OK] qotc/runtime/libqotrt_cpp.a"
