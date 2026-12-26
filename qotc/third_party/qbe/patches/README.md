# QBE 1.3 vendor 补丁记录

来源：QBE 1.3 官方发布 tarball（MIT，`LICENSE` 保留在本目录上级）。
vendor 目录 = 上游 QBE 1.3 源码 + 本目录三份补丁；`test/` 为上游自带测试语料（未改动）。

| 补丁 | 涉及文件 | 内容 |
| --- | --- | --- |
| `0001-win64-abi.patch` | `amd64/emit.c` | Win64 ABI 缺口修死：<br>1) XMM6–XMM14 被静态分配器使用时、以及内部 scratch XMM15（浮点 Oswap、浮点 Odiv 2-地址改写、slot-to-slot copy）被使用时，在 prologue/epilogue 用 `movaps` 保存/恢复（按实际使用集合最小化，需 `%rbp` 的强制建立帧指针）；<br>2) 发射 SEH 展开元数据 `.seh_proc/.seh_pushreg/.seh_setframe/.seh_stackalloc/.seh_endprologue/.seh_endproc`，规模与实际 `subq`/`pushq` 对齐。 |
| `0002-library-mode.patch` | `all.h`, `util.c`, `parse.c`, `main.c`, `Makefile`, 新增 `qbe_io.h`/`qbe_memio.c`/`qbe_lib.h`/`qbe_lib.c`/`qbe_internal.h` | 库模式 API：`qbe_compile_mem()`（**纯内存输入/输出，无临时文件**，不 exit/abort 于 `err()`/`die()`，setjmp/longjmp 返回诊断并 `freeall()` 清理）；把原 `main.c` 的 pass 流水线（`Target T`/`debug[]`/`qbe_emit_function`/`qbe_emit_data`/`qbe_emit_dbgfile`）抽到 `qbe_lib.c`，CLI 与库共用同一份流水线。<br>`qbe_io.h` 把 `fprintf/fputs/fputc/fwrite` 宏映射到包装函数，`qbe_memfile()` 哨兵选中内存输出缓冲，其余 `FILE*`（stderr/CLI 输出）原样透传 libc；`parse.c` 的 `fgetc/ungetc/fscanf` 改为 `qbe_fgetc/qbe_ungetc/qbe_fscanf_float` 包装，CLI 模式透传。<br>第 3 轮补：PHeap 侧表追踪（`qbe_pheap_alloc/free/reset/live_count`），`qbe_compile_mem` 入口/出口/longjmp 错误路径统一 `qbe_pheap_reset()` + 清空 `itbl`，`parse.c` 的 `free(typ[n].name)` 改走 `qbe_pheap_free`（关闭错误路径长生命周期泄漏）。 |
| `0003-sysv-dwarf-cfi.patch` | `amd64/emit.c`, `all.h` | 第 5 轮平台抽象：<br>1) `amd64_sysv_emitfn`（非 Apple）发射完整 DWARF CFI：`.cfi_startproc` / `.cfi_def_cfa_offset` / `.cfi_offset`（rax..r15 DWARF 号，含 rbp 与 callee-saved 精确偏移）/ `.cfi_def_cfa_register %rbp` / epilogue 的 `.cfi_restore` + `.cfi_def_cfa 7,8` + `.cfi_remember_state`/`.cfi_restore_state` / `.cfi_endproc`，使 C++ 异常、`_Unwind_Backtrace` 可正确穿越 QBE 生成的 System V 帧；`amd64_win` 路径保持 SEH+XMM 补丁不变。<br>2) `all.h` 声明 `qbe_pheap_alloc/free/reset/live_count` 原型，修复 GCC 15 `-Werror=implicit-function-declaration` 下 `parse.c` 编译失败。 |

构建方式：
- Linux 主开发端：仓库根 `make -j12`（`Makefile` 统一构建 `qotc/qotc`、`libqbe.a`/`libqotmir_rt.a`/`libqotrt.a`/`libqotrt_cpp.a`，按头文件依赖重编）。
- 独立 CLI（对照用）：`mingw32-make CC=gcc`（`Makefile` 已加入 `qbe_lib.o` 与 `qbe_memio.o`）。
- 嵌入 qotc：`python qotc/tools/build_qbe_lib.py` → `qotc/runtime/libqbe.a`（全部目标源 + 补丁源码，内容哈希增量）；`qotc/build.bat` / Linux `Makefile` 链接进 `qotc`，`qotc --selftest=qbe` 验证内嵌后端。
- 探针：`qotc/tests/qbe_abi/run_probes.py` 的源列表含 `qbe_lib.c` / `qbe_memio.c`。

验证脚本（在仓库根目录运行）：
- `python qotc/tests/qbe_abi/run_probes.py`：Win64 XMM6–XMM15 保存探针 + SEH 指令/C++ 异常穿帧/回溯探针；Linux SysV DWARF CFI/异常穿越/回溯探针；库模式错误返回与 longjmp 恢复、库输出与 CLI 输出一致性（上游 test 语料 × amd64_sysv/amd64_win，0 diff）。
- `python qotc/tests/qbe_abi/run_qbe_win_suite.py`：用上游自带测试语料在平台目标（Windows `amd64_win` / Linux `amd64_sysv`）上做链接+运行语义回归。
- `qotc/qotc.exe --selftest=qbe`：内嵌 QBE 库自检（有效 IL 产 `seh_proc`、坏 IL 返回诊断不退出、失败后可恢复）。
