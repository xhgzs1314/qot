// inline pass（Go 预算 80）：在 PreOwnership 阶段把小函数 MIR 内联进调用点。
#pragma once

#include "qot/passes.h"

namespace qotc {

void pass_inline(PassContext& ctx, Body& body);

}  // namespace qotc
