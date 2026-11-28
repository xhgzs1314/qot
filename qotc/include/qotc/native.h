// QOT native 后端（lir_native.py 的逐条复刻）：LIR → x86-64 AT&T 汇编文本
// （MinGW GAS 语法）。指令编码/重定位/.seh_* 伪指令全部由 GNU as 承担。
//
// 逐字节纪律：本文件产出的 asm 文本必须与 Python `lir_native.generate_asm()`
// **逐字节一致**（标签序号、行序、空行、历史遗留的寄存器选择都在契约内）。
//
// 与 C 后端（cgen.*）共享的资格分析（单一真相源）：
//   * Cgen（lir_cgen.Cg）：追加资格 / 配对守卫 / 跳转目标 / CFG 块 / 可融合；
//   * FastPlanner（lir_cgen.FastPlanner）：N-04 双体快入口规划。
// 注意：与 Python 同构——这里自建 clo_index / _g_upper（Cgen 的同名成员
// 由 planClosures() 填充，native 路径不调用它）。
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "qotc/cgen.h"
#include "qotc/lir.h"

namespace qotc {

// Python lir_native.NativeError。
struct NativeError : std::exception {
    std::string msg;
    explicit NativeError(std::string m) : msg(std::move(m)) {}
    const char* what() const noexcept override { return msg.c_str(); }
};

// Python `lir_native.generate_asm(prog, fast_snaps)`。
std::string nativeGenerateAsm(const LirProgram& prog,
                              const std::map<std::string, LirFunction>* fastSnaps);

// P6：GUI 探测（任一函数 name_table 有 'vg_' 前缀名）——生产链接层
// gui_objects 的挂接口径，与 Python index.py 的 name_table 扫描同源。
bool nativeUsesGui(const LirProgram& prog,
                   const std::map<std::string, LirFunction>* fastSnaps);

}  // namespace qotc
