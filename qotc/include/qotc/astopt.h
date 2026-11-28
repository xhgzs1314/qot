// QOT AST 优化（qotc）—— 逐条复刻 astcomopt.py（--opt 路径）。
//
// 纪律（与方案文档 D7 一致）：**逐位复刻，包括既有行为**。Python 侧
// 的「参数是 tuple、字段可因 None 被丢弃而前移」的形态在这里用
// 「nfields 与字段稠密打包」表达：优化产物的 Node 字段数可能少于该
// kind 的固定字段数（对应 Python 的短 tuple），下游按位置读即可。
#pragma once

#include <cstdint>

#include "qotc/ast.h"

namespace qotc {

// 就地优化（新节点复用同一 arena）。返回优化后的根；
// 整棵树被优化掉时返回 Slot::null()（对应 Python optimize_ast 的 None）。
Slot optimizeAst(Ast* ast, uint32_t root);

}  // namespace qotc
