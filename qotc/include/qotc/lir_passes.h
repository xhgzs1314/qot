// LIR 中端 pass（lir_opt.py 的逐条复刻）。顺序在 index.py 的 AOT 管线里固定。
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "qotc/lir.h"

namespace qotc {

// 内联规模上限（与 lir_opt.py 的常量逐位一致）。
constexpr int kMaxInlineV2Instrs = 120;
constexpr int kMaxInlineV2Depth = 3;
constexpr int kMaxInlineV2Sites = 24;
constexpr int kMaxFuncInstrs = 20000;

// 含闭包/异常特征的函数一律不进槽级改写 pass。
bool hasSpecialOps(const LirFunction& f);
bool isSpecialSlot(int32_t s);

// T-43（v2）：块坐标上的用户函数内联。返回内联点数量。
// 开关：QOT_NO_INLINE=1 关闭。
int inlineCallsV2(LirProgram* prog);

// N-01 全局槽提升：只被 main 触碰的全局槽降级为 main 的局部槽。
// 开关：QOT_NO_PROMOTE=1 关闭。
int promoteGlobals(LirProgram* prog);

// T-44 全程序槽形态分析 + 数值算术改写（导出 f.f64_slots）。
int inferF64(LirProgram* prog);

// 窥孔四连（fold → forward → copy → dead）。QOT_NO_PEEPH / QOT_NO_FOLD /
// QOT_NO_FWD / QOT_NO_COPY / QOT_NO_DEAD 逐个关。
int foldConstLoads(LirProgram* prog);
int forwardStores(LirProgram* prog);
int propagateCopies(LirProgram* prog);
int eliminateDeadSlots(LirProgram* prog);
int peepholeStage(LirProgram* prog);

// N-02 循环去装箱（循环版本化）：只处理最内层自然循环，一轮收工。
// 开关：QOT_NO_UNBOX=1；类型守卫子特性 QOT_NO_TGUARD=1。
int unboxLoops(LirProgram* prog);

// N-04：为用户函数拍 v1 深拷贝快照（prog->fast_snapshots）。
int snapshotUserFuncs(LirProgram* prog);

// F64 组匹配（lir_opt._match_group 逐条复刻；kind: 0=arith 1=cmp 2=neg）。
// 挂在头文件供 pass_ssa.cpp 的 coalesce_f 组头保护复用同一真相源。
struct GroupDesc {
    int kind = 0;
    int len = 0;
    std::vector<int> heads;
    int opIdx = 0;
    int storeIdx = -1;
    std::shared_ptr<LirInstr> src;
};
bool matchGroup(const std::vector<LirInstr>& ins, int k, GroupDesc* out);

// N-03（lir_ssa.py 的逐条复刻）：
//   ssaRegalloc —— v 域 SSA 构造 + 干涉图着色 + 槽合并（infer_f64/unbox 之后、
//                  arena 之前）。开关：QOT_NO_SSA=1。
//   coalesceF   —— f 域 MOV_F 合并（unbox 之后、cgen 之前；组头保护）。
//                  开关：QOT_NO_FCOAL=1。
int ssaRegalloc(LirProgram* prog);
int coalesceF(LirProgram* prog);

// M-PERF（lir_opt.arena_loops 逐条复刻）：循环 arena 回收插桩——最后一步。
// 开关：QOT_NO_ARENA=1。
int arenaLoops(LirProgram* prog);

// 【S4-PERF】调用图递归性判定，供 `qotc run --stage=auto` 决定「哪些函数
// 不该做 F64 拆分 / SSA 槽合并」。返回与 LirProgram::allFuncs() 同序的标记
// （1 = 处在调用环上，含自环）。
//
// **纯启发式**：结论只影响优化档位选择，不参与任何 pass 的语义 —— 判错
// 只损失性能，不会产生错误产物。边口径见实现注释（CALL_DYNAMIC 保守展开）。
std::vector<uint8_t> recursiveFuncs(const LirProgram& prog);

}  // namespace qotc
