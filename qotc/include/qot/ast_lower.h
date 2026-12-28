// AST → QOT-MIR lowering（Round 2 支持子集；未覆盖构造明确报错，不静默降级）。
#pragma once

#include <memory>
#include <string>

#include "qot/mir_module.h"
#include "qot/ty.h"
#include "qotc/ast.h"

namespace qotc {

struct MirLowerResult {
    bool ok = false;
    std::unique_ptr<MirModule> module;
    std::string error;
    uint32_t line = 0;
};

// 将已 parse（+宏展开/协议绑定）的 AST 根节点 lower 成 MirModule。
// 失败时 error 给出具体构造与行号；不产出半成品模块。
MirLowerResult lowerAstToMir(Ast& ast, uint32_t root, TyInterner& tys);

}  // namespace qotc
