// verify_body：每 pass 后的 MIR 不变量校验器（Rust validate × Go checkFunc）。
// 失败产生 ICE 诊断（含 pass 名、函数、MIR dump），绝不 std::abort。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "qot/diag.h"
#include "qot/mir.h"
#include "qot/ty.h"

namespace qotc {

class MirModule;

struct VerifyOptions {
    // 若提供，则校验 decl.ty 必须属于该 TyInterner（唯一类型系统）。
    const TyInterner* types = nullptr;
    // 若提供，供静态「动态域非堆」分类解析内建 Call 返回级别（与 ownership 同一份
    // must-analysis）；缺省时 Call 结果保守视为可能堆对象。
    const MirModule* module = nullptr;
    // 非 0 时按该种子随机化块/局部检查顺序（检测验证器对遍历顺序的隐式依赖）；
    // 不改变语句顺序语义（MIR 语句有序，乱序即改变语义，见验证器说明）。
    uint32_t shuffle_seed = 0;
    // 失败时是否生成 MIR dump 放进 ICE 诊断 note。
    bool include_mir_dump = true;
};

struct VerifyError {
    uint32_t block = UINT32_MAX;  // 关联块，UINT32_MAX = 全局
    std::string message;
};

struct VerifyResult {
    std::vector<VerifyError> errors;
    bool ok() const { return errors.empty(); }
};

// 校验项：
//  1) CFG：块/前驱后继双向一致、终结符目标存在、START 不可跳入、opcode 类别与目标字段合法；
//  2) 槽与类型：Place/投影/操作数池/常量池范围合法、decl.ty 合法、typed-only 指令拒绝 Any/Top；
//  3) SSA（phase==Ssa）：单定义 + 定义支配使用 + 块内先定义后使用；
//  4) 资源守恒（phase!=PreOwnership）：动态域 Retain/Release/Trace 与可鉴符域 Drop
//     在每条路径上配对、无泄漏/重复释放/汇合状态不一致、unwind cleanup 覆盖；
//     phase==PreOwnership 时禁止已出现所有权指令（ownership_elaborate 之前）。
// 若 diag != nullptr 且校验失败：通过 diag->emit_ice 产生带 MIR dump 的 ICE 诊断。
VerifyResult verify_body(const Body& body, const std::string& pass_name, MirPhase phase,
                         DiagCtxt* diag = nullptr, VerifyOptions opts = {});

}  // namespace qotc
