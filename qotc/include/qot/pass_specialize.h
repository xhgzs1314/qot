// specialize（受控单态化 + ty_lattice 驱动去装箱 / guard / 循环版本化，设计 §6.1/§6.2）。
//   * Guard 为 ops.def 唯一声明的运行时类型守卫，AOT/直译器同源执行；
//   * 单函数 pass：基于统一数据流证明的单一运行时 tag 做局部去装箱与循环版本化；
//   * 模块级 pass：对实参 tag 单一的热函数生成受控单态化实例（带入口守卫 +
//     回退原函数），超预算即回退动态 ABI，绝不单态化爆炸。
#pragma once

#include "qot/passes.h"

namespace qotc {

class MirModule;

struct SpecializeStats {
    uint32_t unboxed_locals = 0;
    uint32_t versioned_loops = 0;
    uint32_t specialized_funcs = 0;
    uint32_t rewritten_calls = 0;
};

// 单函数 pass（注册于 PassManager，after inline）：去装箱 + 循环版本化。
void pass_specialize(PassContext& ctx, Body& body);

// 模块级受控单态化（在 PassManager 前调用，克隆体追加到 module 末尾）。
void pass_specialize_module(MirModule& mod, const TyInterner& tys,
                            SpecializeStats* stats = nullptr);

}  // namespace qotc
