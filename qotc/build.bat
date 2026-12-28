@echo off
setlocal
set SRC=qotc\src\common.cpp qotc\src\native_types.cpp qotc\src\lexer.cpp qotc\src\ast.cpp qotc\src\parser.cpp qotc\src\builtins.cpp qotc\src\builtins_gen.cpp qotc\src\sema.cpp qotc\src\inliner.cpp qotc\src\macro.cpp qotc\src\proto.cpp qotc\src\astopt.cpp qotc\src\bytecode.cpp qotc\src\qtc.cpp qotc\src\lir.cpp qotc\src\lir2.cpp qotc\src\lir_passes.cpp qotc\src\pass_ssa.cpp qotc\src\pass_arena.cpp qotc\src\lower.cpp qotc\src\cgen.cpp qotc\src\cgen_flow.cpp qotc\src\cgen_fuse.cpp qotc\src\cgen_fast.cpp qotc\src\cgen_out.cpp qotc\src\native.cpp qotc\src\hash.cpp qotc\src\cli_main.cpp qotc\src\diag.cpp qotc\src\ty.cpp qotc\src\mir.cpp qotc\src\ops_gen.cpp qotc\src\verify.cpp qotc\src\pass_manager.cpp qotc\src\mir_module.cpp qotc\src\mir_interp.cpp qotc\src\ast_lower.cpp qotc\src\pass_ty_lattice.cpp qotc\src\pass_mir_opt.cpp qotc\src\ownership.cpp qotc\src\pass_inline.cpp qotc\src\pass_specialize.cpp qotc\src\qbe_lower.cpp qotc\src\mir_driver.cpp qotc\src\qmod.cpp qotc\src\qfunc_cache.cpp
set S4SRC=qotc\src\interp.cpp qotc\src\interp_dispatch_gen.cpp qotc\src\interp_cli.cpp
set OUT=qotc\qotc.exe
set GUIOBJ=qotc\runtime\gui_qotgui_abi.o qotc\runtime\gui_modern_window.o qotc\runtime\gui_renderer.o qotc\runtime\gui_qotrt_gui.o
set GUILIB=-ld2d1 -ldwrite -lole32 -luuid -lcomctl32 -limm32 -lgdi32 -luser32 -ld3d11 -ldxgi -ldwmapi -lwindowscodecs -lshell32

rem QOT-MIR ops.def generated files must be up to date (single source of truth)
python qotc\tools\gen_qot_ops.py --check
if errorlevel 1 (
  echo [FAIL] gen_qot_ops --check
  exit /b 1
)
rem qotrt.lib: C ABI runtime needed for --native linking; rebuild when runtime headers change.
python qotc\tools\ensure_qotrt.py
if errorlevel 1 (
  echo [FAIL] ensure_qotrt
  exit /b 1
)
rem QBE 1.3 embedded library (in-process backend, no external tool).
python qotc\tools\build_qbe_lib.py
if errorlevel 1 (
  echo [FAIL] build_qbe_lib
  exit /b 1
)
rem QOT-MIR thin runtime bridge (shared by the MIR interpreter and QBE output).
python qotc\tools\build_qotmir_rt.py
if errorlevel 1 (
  echo [FAIL] build_qotmir_rt
  exit /b 1
)
rem -lsecur32 -lcrypt32: TLS client via SChannel, see qot_tls.h
g++ -std=c++17 -O2 -static -ffp-contract=off -Wall -Wextra -Iqotc\include -Iqotc\third_party\qbe -I. %SRC% %S4SRC% qotc\runtime\libqotmir_rt.a qotc\runtime\libqbe.a qotc\runtime\qotrt.lib %GUIOBJ% -lws2_32 -lsecur32 -lcrypt32 %GUILIB% -o %OUT%
if errorlevel 1 (
  echo [FAIL] qotc build
  exit /b 1
)
rem P0: generate extern runtime decl header + C++ linkage library for the C++ AOT backend
python qotc\tools\gen_runtime_decl.py
if errorlevel 1 (
  echo [FAIL] gen_runtime_decl
  exit /b 1
)
g++ -std=c++17 -O2 -ffp-contract=off -w -Iqotc\include -I. -DQOT_RT_CPP_LINKAGE=1 -c ot-asset\c\aot\qotrt_lib.cpp -o qotc\runtime\qotrt_cpp.o
if errorlevel 1 (
  echo [FAIL] qotrt_cpp build
  exit /b 1
)
del /q qotc\runtime\libqotrt_cpp.a 2>nul
ar rcs qotc\runtime\libqotrt_cpp.a qotc\runtime\qotrt_cpp.o
echo [OK] %OUT%
echo [OK] qotc\runtime\libqotrt_cpp.a
