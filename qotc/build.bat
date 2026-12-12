@echo off
setlocal
set SRC=qotc\src\common.cpp qotc\src\lexer.cpp qotc\src\ast.cpp qotc\src\parser.cpp qotc\src\builtins.cpp qotc\src\builtins_gen.cpp qotc\src\sema.cpp qotc\src\inliner.cpp qotc\src\macro.cpp qotc\src\proto.cpp qotc\src\astopt.cpp qotc\src\bytecode.cpp qotc\src\qtc.cpp qotc\src\lir.cpp qotc\src\lir2.cpp qotc\src\lir_passes.cpp qotc\src\pass_ssa.cpp qotc\src\pass_arena.cpp qotc\src\lower.cpp qotc\src\cgen.cpp qotc\src\cgen_flow.cpp qotc\src\cgen_fuse.cpp qotc\src\cgen_fast.cpp qotc\src\cgen_out.cpp qotc\src\native.cpp qotc\src\hash.cpp qotc\src\cli_main.cpp
set S4SRC=qotc\src\interp.cpp qotc\src\interp_dispatch_gen.cpp qotc\src\interp_cli.cpp
set OUT=qotc\qotc.exe
set GUIOBJ=qotc\runtime\gui_qotgui_abi.o qotc\runtime\gui_modern_window.o qotc\runtime\gui_renderer.o qotc\runtime\gui_qotrt_gui.o
set GUILIB=-ld2d1 -ldwrite -lole32 -luuid -lcomctl32 -limm32 -lgdi32 -luser32 -ld3d11 -ldxgi -ldwmapi -lwindowscodecs -lshell32

rem -lsecur32 -lcrypt32：TLS 客户端走 SChannel（SSPI + 证书链/策略），见 qot_tls.h
g++ -std=c++17 -O2 -static -ffp-contract=off -Wall -Wextra -Iqotc\include -I. %SRC% %S4SRC% qotc\runtime\qotrt.lib %GUIOBJ% -lws2_32 -lsecur32 -lcrypt32 %GUILIB% -o %OUT%
if errorlevel 1 (
  echo [FAIL] qotc build
  exit /b 1
)
echo [OK] %OUT%
