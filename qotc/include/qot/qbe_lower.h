// MIR → QBE IL 唯一下降（由 ops.def 的 LowerHook 穷尽分派）与 QBE 编译封装。
// QBE 只承担机器层：SSA/GVN/GCM/指令选择/寄存器分配/发射，不认识 QOT 语义。
#pragma once

#include <string>

#include "qot/mir_module.h"

namespace qotc {

struct QbeLowerResult {
    bool ok = false;
    std::string il;  // 生成的 QBE IL 文本
    std::string error;
};

// 把模块里所有用户函数 + main 包装降成 QBE IL。entry 是 qot_main 的 FuncId。
QbeLowerResult mirToQbeIl(const MirModule& module, FuncId entry);

struct QbeCompileResult {
    bool ok = false;
    std::string asm_text;
    std::string error;
};

// 调用内嵌 QBE 库（qbe_lib.h）把 IL 编译成目标汇编（默认 amd64_win）。
QbeCompileResult qbeCompileIl(const std::string& il, const std::string& target = "amd64_win");

}  // namespace qotc
