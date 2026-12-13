// 字节码 → LIR 降级器（qotc）—— 逐条复刻 lir_lower.py。
#pragma once

#include <memory>

#include "qotc/bytecode.h"
#include "qotc/lir.h"

namespace qotc {

// 复刻 lower_program：主块 → LirProgram（常量池统一 + 内建重标 + verify）。
// 失败抛 CompileError（对应 Python 的 LowerError）。
std::shared_ptr<LirProgram> lowerProgram(const std::shared_ptr<VmCode>& code);

// 【可鉴符】在 LIR pass 改写槽号之后重新推导 typed 槽：以 nativeParamTypes /
// globalNativeTypes 为稳定种子，沿 MOV/ARITH 再传播一次。Cgen 构造时调用。
void recomputeNativeTypes(LirProgram* prog);

}  // namespace qotc
