// 字节码 → LIR 降级器（qotc）—— 逐条复刻 lir_lower.py。
#pragma once

#include <memory>

#include "qotc/bytecode.h"
#include "qotc/lir.h"

namespace qotc {

// 复刻 lower_program：主块 → LirProgram（常量池统一 + 内建重标 + verify）。
// 失败抛 CompileError（对应 Python 的 LowerError）。
std::shared_ptr<LirProgram> lowerProgram(const std::shared_ptr<VmCode>& code);

}  // namespace qotc
