# QOT 统一构建（Linux 主开发端）。
# Windows 侧保留 qotc/build.bat；Linux 侧用本 Makefile 构建 qotc 与全部运行时库。
# 目标：make all / make qotc / make clean
PYTHON ?= python3
CXX ?= g++
CC ?= gcc
AR ?= ar

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Linux)
QOTC_BIN := qotc/qotc
RT_LIB := qotc/runtime/libqotrt.a
QOTC_POSIX_SRC := qotc/src/gui_stub_posix.cpp
LINK_LIBS := -lssl -lcrypto -lpthread -lm -ldl
else
QOTC_BIN := qotc/qotc.exe
RT_LIB := qotc/runtime/qotrt.lib
QOTC_POSIX_SRC := qotc/src/gui_stub_posix.cpp
LINK_LIBS := -lws2_32 -lsecur32 -lcrypt32
endif

QOTC_SRC := \
	qotc/src/common.cpp qotc/src/native_types.cpp qotc/src/lexer.cpp qotc/src/ast.cpp \
	qotc/src/parser.cpp qotc/src/builtins.cpp qotc/src/builtins_gen.cpp qotc/src/sema.cpp \
	qotc/src/inliner.cpp qotc/src/macro.cpp qotc/src/proto.cpp qotc/src/astopt.cpp \
	qotc/src/bytecode.cpp qotc/src/qtc.cpp qotc/src/lir.cpp qotc/src/lir2.cpp \
	qotc/src/lir_passes.cpp qotc/src/pass_ssa.cpp qotc/src/pass_arena.cpp qotc/src/lower.cpp \
	qotc/src/cgen.cpp qotc/src/cgen_flow.cpp qotc/src/cgen_fuse.cpp qotc/src/cgen_fast.cpp \
	qotc/src/cgen_out.cpp qotc/src/native.cpp qotc/src/hash.cpp qotc/src/cli_main.cpp \
	qotc/src/diag.cpp qotc/src/ty.cpp qotc/src/mir.cpp qotc/src/ops_gen.cpp \
	qotc/src/verify.cpp qotc/src/pass_manager.cpp qotc/src/mir_module.cpp \
	qotc/src/mir_interp.cpp qotc/src/ast_lower.cpp qotc/src/pass_ty_lattice.cpp \
	qotc/src/pass_mir_opt.cpp qotc/src/ownership.cpp qotc/src/pass_inline.cpp \
	qotc/src/pass_specialize.cpp \
	qotc/src/qbe_lower.cpp qotc/src/mir_driver.cpp qotc/src/qmod.cpp qotc/src/qfunc_cache.cpp \
	qotc/src/interp.cpp qotc/src/interp_dispatch_gen.cpp qotc/src/interp_cli.cpp \
	$(QOTC_POSIX_SRC)

.PHONY: all qotc runtimes clean test-mir
all: $(QOTC_BIN) $(RT_LIB) qotc/runtime/libqotmir_rt.a qotc/runtime/libqotrt_cpp.a

qotc: $(QOTC_BIN)

runtimes: $(RT_LIB) qotc/runtime/libqotmir_rt.a qotc/runtime/libqotrt_cpp.a

QOTC_HDRS := $(wildcard qotc/include/qot/*.h qotc/include/qotc/*.h) \
	$(wildcard qotc/third_party/qbe/*.h) qot_aot_runtime.h qot_error_contract.h

qotc/qotc: $(QOTC_SRC) $(QOTC_HDRS) qotc/runtime/libqotmir_rt.a qotc/runtime/libqbe.a $(RT_LIB)
	$(PYTHON) qotc/tools/gen_qot_ops.py --check
	$(PYTHON) qotc/tools/gen_gui_stub_posix.py
	$(CXX) -std=c++17 -O2 -ffp-contract=off -Wall -Wextra \
		-Iqotc/include -Iqotc/third_party/qbe -I. \
		$(QOTC_SRC) qotc/runtime/libqotmir_rt.a qotc/runtime/libqbe.a $(RT_LIB) \
		-o $@ $(LINK_LIBS)

qotc/runtime/libqbe.a: FORCE
	CC=$(CC) AR=$(AR) $(PYTHON) qotc/tools/build_qbe_lib.py

qotc/runtime/libqotmir_rt.a: FORCE
	CXX=$(CXX) $(PYTHON) qotc/tools/build_qotmir_rt.py

$(RT_LIB): FORCE
	$(PYTHON) qotc/tools/ensure_qotrt.py

qotc/runtime/libqotrt_cpp.a: $(RT_LIB)
	$(PYTHON) qotc/tools/gen_runtime_decl.py
	$(CXX) -std=c++17 -O2 -ffp-contract=off -w -Iqotc/include -I. \
		-DQOT_RT_CPP_LINKAGE=1 -c ot-asset/c/aot/qotrt_lib.cpp -o qotc/runtime/qotrt_cpp.o
	rm -f $@
	$(AR) rcs $@ qotc/runtime/qotrt_cpp.o

FORCE:

clean:
	rm -f qotc/qotc qotc/runtime/libqbe.a qotc/runtime/libqbe.stamp \
		qotc/runtime/libqotmir_rt.a qotc/runtime/qotmir_rt.stamp \
		$(RT_LIB) qotc/runtime/qotrt_lib.stamp qotc/runtime/qotrt_cpp.o \
		qotc/runtime/libqotrt_cpp.a
	rm -rf qotc/runtime/qbe_obj
