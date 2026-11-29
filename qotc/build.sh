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

SRC="qotc/src/common.cpp qotc/src/lexer.cpp qotc/src/ast.cpp qotc/src/parser.cpp \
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

g++ -std=c++17 -O2 -ffp-contract=off -Wall \
    -Iqotc/include -I. \
    $SRC $S4SRC qotc/src/gui_stub_posix.cpp \
    ot-asset/c/aot/qotrt_lib.cpp \
    -o "$OUT" -lm -lpthread

# --native 的运行时静态库（对位 Windows 的 qotrt/qotrt.lib）：打包进
# qotc/runtime/，`qotc build --native` 的 exeResolveRt 由此解析。
mkdir -p qotc/runtime
g++ -std=c++17 -O2 -ffp-contract=off -Iqotc/include -I. \
    -c ot-asset/c/aot/qotrt_lib.cpp -o /tmp/qotrt_lib_sysv.o
ar rcs qotc/runtime/libqotrt.a /tmp/qotrt_lib_sysv.o
rm -f /tmp/qotrt_lib_sysv.o

echo "[OK] $OUT"
echo "[OK] qotc/runtime/libqotrt.a"
