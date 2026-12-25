// 核心 MIR pass：统一类型格数据流（ty_lattice）与所有权展开（ownership_elaborate）。
#pragma once

#include "qot/passes.h"

namespace qotc {

// 在 QOT-Ty 格上做前向数据流：join 单调（无后写覆盖），校验每条赋值与
// 声明类型兼容、动态/标量域不在无显式 Cast 情况下穿透，并填写 rvalue.result_ty。
// 不合法时抛 MirError（不 abort）。
void pass_ty_lattice(PassContext& ctx, Body& body);

// 按 Rust elaborate_drops × 编译期 RC 的契约在 MIR 上插入显式所有权指令：
//   * 动态域 (Any/Top)  -> Retain/Release/Trace + unwind cleanup
//   * 可鉴符堆对象      -> Drop/DropTerm + unwind cleanup
// 入口 phase 必须为 PreOwnership；结束时置 PostOwnership。
// 只负责 MIR 指令生成（由 verify_body 的资源守恒校验），不改运行期语义。
void pass_ownership_elaborate(PassContext& ctx, Body& body);

// 注册到 PassManager：ty_lattice（Required）、ownership_elaborate
// （OptionalDefaultOff，after ty_lattice）。
class PassManager;
void register_core_passes(PassManager& pm);

}  // namespace qotc
