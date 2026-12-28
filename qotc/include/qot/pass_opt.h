// QOT-MIR 小优化 pass（设计 §2.1 第 6 步：simplify / copyprop / cse / deadcode）。
// 运行在 ownership_elaborate 之前的 PreOwnership 阶段：优化后的 CFG 再由
// ownership_elaborate 精确计算 RC/Drop 点，避免优化破坏资源守恒。
#pragma once

#include "qot/passes.h"

namespace qotc {

void pass_simplify(PassContext& ctx, Body& body);
void pass_copyprop(PassContext& ctx, Body& body);
void pass_cse(PassContext& ctx, Body& body);
void pass_deadcode(PassContext& ctx, Body& body);

void register_opt_passes(PassManager& pm);

}  // namespace qotc
