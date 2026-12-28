// ownership_elaborate：编译期算出显式 Retain/Release/Drop/Trace 与 unwind
// cleanup（Rust elaborate_drops 数据流骨架 × CPython RC 的编译期化）。
//
// 入口契约：phase == PreOwnership（MIR 中不得已有所有权指令）。
// 出口契约：phase == PostOwnership，verify_body 的资源守恒检查通过：
//   * 动态域 (Any/Top)     -> Retain / Release / Trace
//   * 可鉴符堆对象         -> Drop / DropTerm
//   * 每条路径上拥有资源的局部变量在覆盖前、离开作用域（非 live-out）前、
//     Return/Throw 前都被显式释放；Call/DropTerm 的 unwind 边生成 cleanup 块。
// 本 pass 只生成 MIR 指令；运行期引用计数回收属于薄运行时的后续单元。
#include "qot/pass_core.h"
#include "qot/pass_inline.h"
#include "qot/pass_opt.h"
#include "qot/pass_specialize.h"
#include "qot/nonheap.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <string>
#include <vector>

namespace qotc {
namespace {

enum class OwnKind : uint8_t { None = 0, Dynamic = 1, Typed = 2 };

OwnKind kindOfPlace(const Body& body, Place p) {
    if (!p.valid() || p.local.index() >= body.locals.len()) return OwnKind::None;
    Ty t = body.locals[p.local].ty;
    if (!t) return OwnKind::None;
    if (ty_is_dynamic_rc(t)) return OwnKind::Dynamic;
    if (ty_is_typed_heap_object(t)) return OwnKind::Typed;
    return OwnKind::None;
}

Statement ownStmt(Op op, Place p) {
    Statement s;
    s.op = op;
    s.place = p;
    return s;
}

Statement releaseStmt(OwnKind k, Place p) {
    return ownStmt(k == OwnKind::Typed ? Op::Drop : Op::Release, p);
}

struct Bits {
    std::vector<uint64_t> w;
    explicit Bits(uint32_t n = 0) : w((n + 63) / 64, 0) {}
    void set(uint32_t i) { w[i / 64] |= (uint64_t(1) << (i % 64)); }
    void clear(uint32_t i) { w[i / 64] &= ~(uint64_t(1) << (i % 64)); }
    bool test(uint32_t i) const { return (w[i / 64] >> (i % 64)) & 1u; }
    bool join(const Bits& o) {
        bool changed = false;
        for (size_t i = 0; i < w.size(); ++i) {
            uint64_t nw = w[i] | o.w[i];
            if (nw != w[i]) { w[i] = nw; changed = true; }
        }
        return changed;
    }
    void unionWith(const Bits& o) {
        for (size_t i = 0; i < w.size(); ++i) w[i] |= o.w[i];
    }
    void minus(const Bits& o) {
        for (size_t i = 0; i < w.size(); ++i) w[i] &= ~o.w[i];
    }
};

using State = std::vector<uint8_t>;  // 0=Uninit, 1=Owned

struct BlockPlan {
    std::vector<std::vector<Statement>> pre;  // pre[i] 插在原语句 i 之前；pre[n] 在终结符前
    bool hasCallUnwind = false;
    std::vector<LocalId> cleanupLocals;  // 需要在新 cleanup 块里释放的局部量
    bool hasDropUnwind = false;
    std::vector<LocalId> dropCleanupLocals;
};

}  // namespace

void pass_ownership_elaborate(PassContext& ctx, Body& body) {
    if (body.phase != MirPhase::PreOwnership) {
        throw MirError("ownership_elaborate: 输入 phase 必须是 PreOwnership（不能重复运行）");
    }
    const uint32_t nblk = body.blocks.len();
    const uint32_t nloc = body.locals.len();
    if (nblk == 0) {
        body.phase = MirPhase::PostOwnership;
        return;
    }

    // 输入不得已经含所有权指令
    for (uint32_t bi = 0; bi < nblk; ++bi) {
        const BlockData& blk = body.blocks[BlockId(bi)];
        for (const Statement& s : blk.statements) {
            if (s.op == Op::Retain || s.op == Op::Release || s.op == Op::Drop ||
                s.op == Op::Trace) {
                throw MirError("ownership_elaborate: 输入已在 bb" + std::to_string(bi) +
                               " 含所有权指令 " + op_name(s.op));
            }
        }
        if (blk.terminator.op == Op::DropTerm) {
            throw MirError("ownership_elaborate: 输入已在 bb" + std::to_string(bi) +
                           " 含 DropTerm");
        }
    }

    std::vector<OwnKind> kinds(nloc, OwnKind::None);
    // 第 10 轮：静态「动态域非堆」分类（与 verify_body 同一份 must-analysis）。
    // 被证明恒为标量 V16 tag（非堆）的 Any 局部不产生所有权义务（Retain/Release
    // 在运行期对它恒为 no-op，因而跳过不改变可观测语义与资源守恒）。
    const std::vector<uint8_t> nhClass = classify_dynamic_nonheap(body, ctx.module);
    for (uint32_t i = 0; i < nloc; ++i) {
        kinds[i] = kindOfPlace(body, Place::of(LocalId(i)));
        if (kinds[i] == OwnKind::Dynamic && i < nhClass.size() && nhClass[i] >= 1)
            kinds[i] = OwnKind::None;
    }
    auto isOwned = [&](uint32_t li) { return kinds[li] != OwnKind::None; };

    // ---- 0.5 支配关系与 try 活跃区（try 体内资源须存活到 catch/finally 汇合）----
    std::vector<std::vector<uint8_t>> dom(nblk, std::vector<uint8_t>(nblk, 1));
    dom[Body::entry().index()].assign(nblk, 0);
    dom[Body::entry().index()][Body::entry().index()] = 1;
    bool domChanged = true;
    while (domChanged) {
        domChanged = false;
        for (uint32_t bi = 1; bi < nblk; ++bi) {
            std::vector<uint8_t> nd(nblk, 0);
            bool first = true;
            for (BlockId p : body.preds[bi]) {
                if (!p.valid() || p.index() >= nblk) continue;
                if (first) { nd = dom[p.index()]; first = false; }
                else for (uint32_t k = 0; k < nblk; ++k) nd[k] &= dom[p.index()][k];
            }
            nd[bi] = 1;
            if (nd != dom[bi]) { dom[bi] = nd; domChanged = true; }
        }
    }
    struct TrySite { uint32_t blk; uint32_t slot; uint32_t leaveBlk; };
    std::vector<TrySite> trySites;
    std::vector<std::pair<uint32_t, uint32_t>> leaveSites;
    for (uint32_t bi = 0; bi < nblk; ++bi) {
        const BlockData& blk = body.blocks[BlockId(bi)];
        for (uint32_t si = 0; si < blk.statements.size(); ++si) {
            if (blk.statements[si].op == Op::TryEnter)
                trySites.push_back({bi, blk.statements[si].disc, nblk});
            else if (blk.statements[si].op == Op::TryLeave)
                leaveSites.push_back({bi, si});
        }
    }
    for (auto& ts : trySites) {
        for (const auto& lv : leaveSites) {
            const BlockData& b = body.blocks[BlockId(lv.first)];
            if (b.statements[lv.second].disc != ts.slot) continue;
            if (dom[lv.first][ts.blk] && (lv.first != ts.blk || lv.second > 0)) {
                ts.leaveBlk = lv.first;
                break;
            }
        }
    }
    std::vector<uint8_t> tryRegion(nblk, 0);
    for (uint32_t bi = 0; bi < nblk; ++bi) {
        for (const auto& ts : trySites) {
            if (!dom[bi][ts.blk]) continue;
            if (ts.leaveBlk < nblk && dom[bi][ts.leaveBlk] &&
                (ts.leaveBlk != ts.blk || bi != ts.blk)) continue;
            tryRegion[bi] = 1;
            break;
        }
    }
    // try 保护集：在 try 活跃区内保护「landing 侧（catch/finally 入口）确实
    // 活跃使用的 Owned 形参」（含隐藏 Env 句柄），其余形参照常按活跃性归一。
    // 放在 liveness 之后计算，避免未使用形参在部分路径被归一、部分被保护。

    // ---- 1. 活跃性分析（使用/定义 + 反向数据流）----
    std::vector<Bits> use(nblk, Bits(nloc)), def(nblk, Bits(nloc));
    for (uint32_t bi = 0; bi < nblk; ++bi) {
        const BlockData& blk = body.blocks[BlockId(bi)];
        for (const Statement& s : blk.statements) {
            ops_for_each_use(s, body, [&](Place p) {
                if (p.valid() && p.local.index() < nloc && !def[bi].test(p.local.index()))
                    use[bi].set(p.local.index());
            });
            ops_for_each_escape(s, body, [&](Place p) {
                if (p.valid() && p.local.index() < nloc && !def[bi].test(p.local.index()))
                    use[bi].set(p.local.index());
            });
            ops_for_each_def(s, body, [&](Place p) {
                if (p.valid() && p.local.index() < nloc) def[bi].set(p.local.index());
            });
        }
        const Terminator& t = blk.terminator;
        ops_for_each_use(t, body, [&](Place p) {
            if (p.valid() && p.local.index() < nloc && !def[bi].test(p.local.index()))
                use[bi].set(p.local.index());
        });
        ops_for_each_escape(t, body, [&](Place p) {
            if (p.valid() && p.local.index() < nloc && !def[bi].test(p.local.index()))
                use[bi].set(p.local.index());
        });
        ops_for_each_def(t, body, [&](Place p) {
            if (p.valid() && p.local.index() < nloc) def[bi].set(p.local.index());
        });
    }
    std::vector<Bits> liveIn(nblk, Bits(nloc)), liveOut(nblk, Bits(nloc));
    bool liveChanged = true;
    while (liveChanged) {
        liveChanged = false;
        for (uint32_t bi = nblk; bi-- > 0;) {
            Bits out(nloc);
            const BlockData& blk = body.blocks[BlockId(bi)];
            ops_for_each_successor(blk.terminator, body, [&](BlockId succ, EdgeKind) {
                if (succ.valid() && succ.index() < nblk) out.unionWith(liveIn[succ.index()]);
            });
            Bits in = use[bi];
            Bits tmp = out;
            tmp.minus(def[bi]);
            in.unionWith(tmp);
            if (liveOut[bi].join(out)) liveChanged = true;
            if (liveIn[bi].join(in)) liveChanged = true;
        }
    }

    // terminator 使用的局部量集合（这些不能在终结符前被释放）
    auto termUseSet = [&](const Terminator& t) {
        Bits b(nloc);
        auto add = [&](Place p) {
            if (p.valid() && p.local.index() < nloc) b.set(p.local.index());
        };
        ops_for_each_use(t, body, add);
        ops_for_each_escape(t, body, add);
        return b;
    };

    auto sameState = [&](const State& a, const State& b) {
        for (uint32_t i = 0; i < nloc; ++i)
            if (isOwned(i) && a[i] != b[i]) return false;
        return true;
    };

    std::vector<Bits> keep(nblk, Bits(nloc));
    {
        for (const auto& ts : trySites) {
            Bits mask(nloc);
            const BlockData& tb = body.blocks[BlockId(ts.blk)];
            BlockId disp;
            if (tb.terminator.cases_n > 0 &&
                tb.terminator.cases_off < body.switch_cases.size()) {
                // TryEnter 紧跟 condBranch(hit, dispatch, tryBody)：首 case 为 landing 侧入口
                const BlockId c0 = body.switch_cases[tb.terminator.cases_off].target;
                if (c0.valid() && c0.index() < nblk) disp = c0;
            }
            if (!disp.valid() && ts.slot != kInvalidId) {
                // 兜底：否则沿 otherwise / target
                if (tb.terminator.otherwise.valid()) disp = tb.terminator.otherwise;
                else if (tb.terminator.target.valid()) disp = tb.terminator.target;
            }
            if (disp.valid() && disp.index() < nblk) {
                // 形参（含隐藏 Env）在函数生命周期始终持有；其余局部量若在
                // landing 入口（catch/finally/异常汇合后的可达路径）活跃，也必须
                // 保留，否则异常展开释放后 catch 会读到已释放槽。
                for (uint32_t li = 1; li < nloc; ++li) {
                    if (!isOwned(li)) continue;
                    if (li <= body.arg_count || liveIn[disp.index()].test(li)) mask.set(li);
                }
            }
            for (uint32_t bi = 0; bi < nblk; ++bi) {
                if (!dom[bi][ts.blk]) continue;
                if (ts.leaveBlk < nblk && dom[bi][ts.leaveBlk] &&
                    (ts.leaveBlk != ts.blk || bi != ts.blk))
                    continue;
                for (uint32_t li = 0; li < nloc; ++li)
                    if (mask.test(li)) keep[bi].set(li);
            }
        }
    }

    // ---- 2. 前向状态模拟（干跑）与最终计划 ----
    std::vector<State> stateIn(nblk, State(nloc, 0));
    std::vector<uint8_t> reached(nblk, 0);

    // 模拟单个块；collect=true 时输出插入计划
    auto simulateBlock = [&](uint32_t bi, const State& in, bool collect,
                             BlockPlan* plan, State* outNormal, State* outUnwind,
                             bool* hasNormal, bool* hasUnwind) -> void {
        const BlockData& blk = body.blocks[BlockId(bi)];
        State cur = in;
        const uint32_t nst = static_cast<uint32_t>(blk.statements.size());
        if (collect) {
            plan->pre.assign(nst + 1, {});
        }
        auto pushPre = [&](uint32_t idx, Statement s) {
            if (collect) plan->pre[idx].push_back(std::move(s));
        };
        // 原语句逐条模拟
        for (uint32_t si = 0; si < nst; ++si) {
            const Statement& s = blk.statements[si];
            if (s.op != Op::Assign) {
                if (s.op == Op::Nop || s.op == Op::ArenaPush || s.op == Op::ArenaReset) continue;
                if (s.op == Op::SetDiscriminant || s.op == Op::TryEnter || s.op == Op::TryLeave) continue;
                throw MirError("ownership_elaborate: 不支持的语句 " + std::string(op_name(s.op)));
            }
            const Rvalue& rv = s.rvalue;
            // 读操作数检查 + 复制/聚合的 Retain
            auto usePlace = [&](Place p, bool retainIfOwnedDynamic) {
                if (!p.valid() || p.local.index() >= nloc) return;
                const uint32_t li = p.local.index();
                if (!isOwned(li)) return;
                if (cur[li] == 0) {
                    throw MirError("ownership_elaborate: bb" + std::to_string(bi) +
                                   " 读取未持有资源的 l" + std::to_string(li));
                }
                if (retainIfOwnedDynamic && kinds[li] == OwnKind::Dynamic) {
                    pushPre(si, ownStmt(Op::Retain, Place::of(LocalId(li))));
                }
            };
            if (rv.op == Op::Copy) {
                if (rv.a.valid() && rv.a.local.index() < nloc) {
                    const uint32_t li = rv.a.local.index();
                    if (kinds[li] == OwnKind::Typed && isOwned(li))
                        throw MirError("ownership_elaborate: 可鉴符对象不支持 Copy（值语义深拷贝未实现，需改用 Move）：l" +
                                       std::to_string(li));
                    if (kinds[li] == OwnKind::Dynamic) usePlace(rv.a, true);
                    else if (isOwned(li)) usePlace(rv.a, false);
                }
            } else if (rv.op == Op::Move) {
                if (rv.a.valid() && rv.a.local.index() < nloc) {
                    usePlace(rv.a, false);
                }
            } else if (rv.op == Op::Aggregate) {
                for (uint32_t k = 0; k < rv.operands.n; ++k) {
                    const uint32_t idx = rv.operands.off + k;
                    if (idx >= body.operand_pool.size()) break;
                    const Place p = body.operand_pool[idx];
                    usePlace(p, true);
                }
            } else {
                ops_for_each_use(s, body, [&](Place p) { usePlace(p, false); });
            }
            // 目标处理
            const bool dstOwned = s.place.valid() && s.place.local.index() < nloc &&
                                  isOwned(s.place.local.index());
            const uint32_t dli = dstOwned ? s.place.local.index() : 0;
            if (dstOwned) {
                if (rv.op == Op::Copy && kinds[dli] == OwnKind::Typed) {
                    throw MirError("ownership_elaborate: 可鉴符对象（l" +
                                   std::to_string(dli) + "）不支持 Copy 赋值");
                }
                const bool moveSelf = (rv.op == Op::Move && rv.a.valid() &&
                                       rv.a.local == s.place.local);
                if (!moveSelf && cur[dli] == 1) {
                    pushPre(si, releaseStmt(kinds[dli], Place::of(LocalId(dli))));
                    cur[dli] = 0;
                }
                if (moveSelf) cur[dli] = 0;  // Move 源被消费，随后赋值重新持有
            }
            if (rv.op == Op::Move && rv.a.valid() && rv.a.local.index() < nloc) {
                const uint32_t sli = rv.a.local.index();
                if (isOwned(sli)) cur[sli] = 0;
            }
            if (dstOwned) cur[dli] = 1;
        }

        // 终结符
        const Terminator& t = blk.terminator;
        const Bits tUses = termUseSet(t);

        *hasNormal = false;
        *hasUnwind = false;
        switch (t.op) {
            case Op::Goto:
            case Op::SwitchInt: {
                *outNormal = cur;
                *hasNormal = true;
                break;
            }
            case Op::Return: {
                if (t.place.valid() && t.place.local.index() < nloc) {
                    const uint32_t rli = t.place.local.index();
                    if (isOwned(rli) && cur[rli] != 1) {
                        throw MirError("ownership_elaborate: Return 返回未持有资源的 l" +
                                       std::to_string(rli));
                    }
                }
                for (uint32_t li = 0; li < nloc; ++li) {
                    if (!isOwned(li) || cur[li] != 1) continue;
                    if (t.place.valid() && t.place.local.index() == li) continue;
                    pushPre(nst, releaseStmt(kinds[li], Place::of(LocalId(li))));
                    cur[li] = 0;
                }
                *outNormal = cur;
                *hasNormal = false;
                break;
            }
            case Op::Throw: {
                // 异常值 Owned 检查；有 unwind 边则状态原样交给 cleanup 块，
                // 无 unwind（转发/终结）则释放其余资源。
                if (t.place.valid() && t.place.local.index() < nloc) {
                    const uint32_t eli = t.place.local.index();
                    if (isOwned(eli) && cur[eli] != 1) {
                        throw MirError("ownership_elaborate: Throw 抛出未持有资源的 l" +
                                       std::to_string(eli));
                    }
                }
                if (t.unwind.valid()) {
                    *outUnwind = cur;
                    *hasUnwind = true;
                } else {
                    for (uint32_t li = 0; li < nloc; ++li) {
                        if (!isOwned(li) || cur[li] != 1) continue;
                        if (t.place.valid() && t.place.local.index() == li) continue;
                        if (!keep.empty() && keep[bi].test(li)) continue;
                        pushPre(nst, releaseStmt(kinds[li], Place::of(LocalId(li))));
                        cur[li] = 0;
                    }
                    *hasNormal = false;
                }
                break;
            }
            case Op::Call: {
                // 操作数中的动态拥有者：Retain（callee 获得一份所有权）
                for (uint32_t k = 0; k < t.operands.n; ++k) {
                    const uint32_t idx = t.operands.off + k;
                    if (idx >= body.operand_pool.size()) break;
                    const Place p = body.operand_pool[idx];
                    if (!p.valid() || p.local.index() >= nloc) continue;
                    const uint32_t li = p.local.index();
                    if (!isOwned(li)) continue;
                    if (cur[li] == 0)
                        throw MirError("ownership_elaborate: Call 实参 l" +
                                       std::to_string(li) + " 未持有资源");
                    if (kinds[li] == OwnKind::Dynamic)
                        pushPre(nst, ownStmt(Op::Retain, Place::of(LocalId(li))));
                }
                const bool dstOwned = t.place.valid() && t.place.local.index() < nloc &&
                                      isOwned(t.place.local.index());
                const uint32_t dli = dstOwned ? t.place.local.index() : 0;
                if (dstOwned) {
                    if (tUses.test(dli))
                        throw MirError("ownership_elaborate: Call 目标 l" +
                                       std::to_string(dli) +
                                       " 同时作为实参且持有资源（不支持就地覆盖）");
                    if (cur[dli] == 1) {
                        pushPre(nst, releaseStmt(kinds[dli], Place::of(LocalId(dli))));
                        cur[dli] = 0;
                    }
                }
                // 正常后继已死、且不受 try landing 保护的拥有者：在 Call 前先释放
                // 调用方自有引用（callee 的所有权已由上方 Retain 另行持有）。
                // 这样异常展开时无需逐 Call 进入 unwind cleanup 块也不会泄漏死临时量。
                if (t.target.valid() && t.target.index() < nblk) {
                    const Bits& liveDest = liveIn[t.target.index()];
                    for (uint32_t li = 1; li < nloc; ++li) {
                        if (li <= body.arg_count) continue;  // 形参生命周期由 Return/Throw 管理
                        if (!isOwned(li) || cur[li] != 1) continue;
                        if (dstOwned && li == dli) continue;
                        if (keep[bi].test(li)) continue;
                        if (liveDest.test(li)) continue;
                        pushPre(nst, releaseStmt(kinds[li], Place::of(LocalId(li))));
                        cur[li] = 0;
                    }
                }
                // unwind cleanup：此刻仍持有的所有拥有者（Call 前状态）
                // 死局部在 normal 边由 trampoline 释放（见最终改写阶段）。
                std::vector<LocalId> cleanup;
                for (uint32_t li = 0; li < nloc; ++li) {
                    if (isOwned(li) && cur[li] == 1 &&
                        (keep.empty() || !keep[bi].test(li)))
                        cleanup.push_back(LocalId(li));
                }
                if (collect) {
                    // verify 要求：Call 可能抛出且存在任意活跃拥有资源时必须有 unwind 边；
                    // 即使活跃 landing 保护了全部资源（cleanup 为空），也生成空 cleanup 转发块。
                    for (uint32_t li = 0; li < nloc; ++li)
                        if (isOwned(li) && cur[li] == 1) plan->hasCallUnwind = true;
                    plan->cleanupLocals = cleanup;
                }
                State after = cur;
                if (dstOwned) after[dli] = 1;
                *outNormal = after;
                *hasNormal = true;
                // unwind 目标由最终计划创建；干跑阶段不回写原 CFG 边
                break;
            }
            case Op::DropTerm: {
                const uint32_t pli = t.place.valid() ? t.place.local.index() : kInvalidId;
                if (pli >= nloc || kinds[pli] != OwnKind::Typed) {
                    throw MirError("ownership_elaborate: DropTerm 需要可鉴符堆对象");
                }
                if (cur[pli] != 1)
                    throw MirError("ownership_elaborate: DropTerm 作用于未持有资源的 l" +
                                   std::to_string(pli));
                // unwind 状态含 place 本身（verifier 口径），cleanup 释放全部当前拥有者
                std::vector<LocalId> cleanup;
                for (uint32_t li = 0; li < nloc; ++li) {
                    if (isOwned(li) && cur[li] == 1 &&
                        (keep.empty() || !keep[bi].test(li)))
                        cleanup.push_back(LocalId(li));
                }
                if (collect) {
                    for (uint32_t li = 0; li < nloc; ++li)
                        if (isOwned(li) && cur[li] == 1) plan->hasDropUnwind = true;
                    plan->dropCleanupLocals = cleanup;
                }
                State after = cur;
                after[pli] = 0;
                *outNormal = after;
                *hasNormal = true;
                break;
            }
            case Op::Unreachable:
                *hasNormal = false;
                break;
            default:
                throw MirError(std::string("ownership_elaborate: 未知终结符 ") + op_name(t.op));
        }
    };

    // 初始化 entry 状态：拥有的参数初始为 Owned
    for (uint32_t li = 1; li <= body.arg_count && li < nloc; ++li) {
        if (isOwned(li)) stateIn[Body::entry().index()][li] = 1;
    }
    reached[Body::entry().index()] = 1;
    std::deque<uint32_t> queue;
    queue.push_back(Body::entry().index());
    std::vector<uint8_t> inQueue(nblk, 0);
    inQueue[Body::entry().index()] = 1;

    while (!queue.empty()) {
        const uint32_t bi = queue.front();
        queue.pop_front();
        inQueue[bi] = 0;
        BlockPlan tmpPlan;
        State outN(nloc, 0), outU(nloc, 0);
        bool hasN = false, hasU = false;
        simulateBlock(bi, stateIn[bi], false, &tmpPlan, &outN, &outU, &hasN, &hasU);
        if (std::getenv("QOT_OWN_DEBUG")) {
            std::fprintf(stderr, "[own] bb%u in:", bi);
            for (uint32_t i = 0; i < nloc; ++i)
                if (isOwned(i)) std::fprintf(stderr, " l%u=%u", i, (unsigned)stateIn[bi][i]);
            std::fprintf(stderr, " | liveOut:");
            for (uint32_t i = 0; i < nloc; ++i)
                if (isOwned(i) && liveOut[bi].test(i)) std::fprintf(stderr, " l%u", i);
            std::fprintf(stderr, " | out:");
            for (uint32_t i = 0; i < nloc; ++i)
                if (isOwned(i)) std::fprintf(stderr, " l%u=%u", i, (unsigned)outN[i]);
            std::fprintf(stderr, "\n");
        }
        const BlockData& blk = body.blocks[BlockId(bi)];
        // 输入（PreOwnership）约定 Call/DropTerm 尚无 unwind 边；Throw 可有 cleanup。
        if (blk.terminator.op == Op::Call || blk.terminator.op == Op::DropTerm) {
            if (blk.terminator.unwind.valid()) {
                throw MirError("ownership_elaborate: 输入 Call/DropTerm 不应预先带 unwind 边");
            }
        }
        ops_for_each_successor(blk.terminator, body, [&](BlockId succ, EdgeKind kind) {
            if (!succ.valid() || succ.index() >= nblk) return;
            if (kind == EdgeKind::Unwind) {
                if (!hasU) return;
            } else if (!hasN) {
                return;
            }
            State st = (kind == EdgeKind::Unwind) ? outU : outN;
            if (kind != EdgeKind::Unwind) {
                // 边归一化：非 live-in 的拥有资源在该边上释放（由 Goto/Switch/Call
                // 后继 trampoline / 调用点后在最终阶段插入显式 Release/Drop）。
                // keep 保护集只能在离开 try 之后释放。
                for (uint32_t li = 0; li < nloc; ++li) {
                    if (!isOwned(li)) continue;
                    // 形参（含隐藏 Env 句柄）在函数生命周期内始终持有：catch/finally
                    // 经运行时 landing 使用时状态必须与 CFG 各路径一致；仅在
                    // Return/Throw 清理时释放。
                    if (li >= 1 && li <= body.arg_count) continue;
                    // keep 保护：仅当后继仍在 try 活跃区（异常可随时跳 landing），
                    // 或后继确实使用该资源；进入 finally/外层汇合时按活跃性归一。
                    if (keep[bi].test(li) &&
                        (tryRegion[succ.index()] || liveIn[succ.index()].test(li)))
                        continue;
                    if (st[li] == 1 && !liveIn[succ.index()].test(li)) st[li] = 0;
                }
            }
            if (!reached[succ.index()]) {
                reached[succ.index()] = 1;
                stateIn[succ.index()] = st;
                if (!inQueue[succ.index()]) {
                    inQueue[succ.index()] = 1;
                    queue.push_back(succ.index());
                }
            } else if (!sameState(stateIn[succ.index()], st)) {
                std::string det;
                for (uint32_t li = 0; li < nloc; ++li)
                    if (isOwned(li) && stateIn[succ.index()][li] != st[li])
                        det += " l" + std::to_string(li) + ":" +
                               std::to_string((int)stateIn[succ.index()][li]) + "->" +
                               std::to_string((int)st[li]);
                throw MirError("ownership_elaborate: 控制流汇合处所有权状态不一致（bb" +
                               std::to_string(succ.index()) + " from bb" +
                               std::to_string(bi) + ":" + det + "）");
            }
        });
    }

    // ---- 3. 最终：按固定 in-state 生成计划并改写 CFG ----
    std::vector<BlockPlan> plans(nblk);
    std::vector<uint8_t> origReached = reached;
    std::vector<State> fixedIn = stateIn;
    std::vector<State> planOut(nblk, State(nloc, 0));
    for (uint32_t bi = 0; bi < nblk; ++bi) {
        if (!origReached[bi]) continue;
        State outN(nloc, 0), outU(nloc, 0);
        bool hasN = false, hasU = false;
        simulateBlock(bi, fixedIn[bi], true, &plans[bi], &outN, &outU, &hasN, &hasU);
        planOut[bi] = outN;
    }

    auto cleanupForEdge = [&](uint32_t bi, BlockId dest) {
        std::vector<LocalId> rel;
        if (!dest.valid() || dest.index() >= nblk) return rel;
        const State& st = planOut[bi];
        for (uint32_t li = 0; li < nloc; ++li) {
            if (li >= 1 && li <= body.arg_count) continue;  // 形参活到 Return/Throw
            // try 活跃区内：landing 保护集里的资源不得在正常边上提前释放
            // （运行时异常可从任意点跳到 catch/finally 使用这些句柄）。
            const bool protectedByTry =
                keep[bi].test(li) &&
                (tryRegion[dest.index()] || liveIn[dest.index()].test(li));
            if (isOwned(li) && st[li] == 1 && !liveIn[dest.index()].test(li) &&
                !protectedByTry)
                rel.push_back(LocalId(li));
        }
        return rel;
    };
    auto addTrampoline = [&](const std::vector<LocalId>& rel, BlockId dest) -> BlockId {
        BlockId tb = body.blocks.push(BlockData{});
        BlockData& b = body.blocks[tb];
        for (LocalId li : rel) {
            b.statements.push_back(releaseStmt(kinds[li.index()], Place::of(li)));
        }
        Terminator g;
        g.op = Op::Goto;
        g.target = dest;
        b.terminator = g;
        return tb;
    };

    // 应用插入 + 创建 cleanup 块
    for (uint32_t bi = 0; bi < nblk; ++bi) {
        if (!origReached[bi]) continue;
        BlockPlan& plan = plans[bi];
        BlockData& blk = body.blocks[BlockId(bi)];
        std::vector<Statement> merged;
        merged.reserve(blk.statements.size() + 8);
        for (uint32_t si = 0; si < blk.statements.size(); ++si) {
            for (auto& ps : plan.pre[si]) merged.push_back(std::move(ps));
            merged.push_back(std::move(blk.statements[si]));
        }
        for (auto& ps : plan.pre[blk.statements.size()]) merged.push_back(std::move(ps));
        blk.statements = std::move(merged);

        if (blk.terminator.op == Op::Call) {
            if (plan.hasCallUnwind) {
                BlockId cu = body.blocks.push(BlockData{});
                BlockData& cb = body.blocks[cu];
                for (LocalId li : plan.cleanupLocals) {
                    cb.statements.push_back(releaseStmt(kinds[li.index()], Place::of(li)));
                }
                Terminator rethrow;
                rethrow.op = Op::Throw;
                rethrow.place = Place{};  // 无异常值（已完成清理的转发）
                cb.terminator = rethrow;
                // body.blocks.push 可能重分配 vector；必须重新取引用/索引写回
                body.blocks[BlockId(bi)].terminator.unwind = cu;
            } else {
                body.blocks[BlockId(bi)].terminator.unwind = BlockId{};
            }
        }
        if (body.blocks[BlockId(bi)].terminator.op == Op::DropTerm) {
            if (plan.hasDropUnwind) {
                BlockId cu = body.blocks.push(BlockData{});
                BlockData& cb = body.blocks[cu];
                for (LocalId li : plan.dropCleanupLocals) {
                    cb.statements.push_back(releaseStmt(kinds[li.index()], Place::of(li)));
                }
                Terminator rethrow;
                rethrow.op = Op::Throw;
                rethrow.place = Place{};
                cb.terminator = rethrow;
                body.blocks[BlockId(bi)].terminator.unwind = cu;
            } else {
                body.blocks[BlockId(bi)].terminator.unwind = BlockId{};
            }
        }
        // 正常边清理：把在该边上已死（不在后继 liveIn）的拥有资源在边 trampoline
        // 中释放。SwitchInt/Call 的多后继各走各自 trampoline，保证汇合状态一致。
        const Op termOp = body.blocks[BlockId(bi)].terminator.op;
        if (termOp == Op::Goto) {
            const BlockId dest = body.blocks[BlockId(bi)].terminator.target;
            auto rel = cleanupForEdge(bi, dest);
            if (!rel.empty()) {
                const BlockId tb = addTrampoline(rel, dest);
                body.blocks[BlockId(bi)].terminator.target = tb;
            }
        } else if (termOp == Op::SwitchInt) {
            const uint32_t off = body.blocks[BlockId(bi)].terminator.cases_off;
            const uint32_t n = body.blocks[BlockId(bi)].terminator.cases_n;
            for (uint32_t ci = 0; ci < n; ++ci) {
                const uint32_t idx = off + ci;
                if (idx >= body.switch_cases.size()) break;
                const BlockId dest = body.switch_cases[idx].target;
                auto rel = cleanupForEdge(bi, dest);
                if (!rel.empty()) {
                    const BlockId tb = addTrampoline(rel, dest);
                    body.switch_cases[idx].target = tb;
                }
            }
            const BlockId odest = body.blocks[BlockId(bi)].terminator.otherwise;
            auto orel = cleanupForEdge(bi, odest);
            if (!orel.empty()) {
                const BlockId tb = addTrampoline(orel, odest);
                body.blocks[BlockId(bi)].terminator.otherwise = tb;
            }
        } else if (termOp == Op::Call || termOp == Op::DropTerm) {
            const BlockId dest = body.blocks[BlockId(bi)].terminator.target;
            auto rel = cleanupForEdge(bi, dest);
            if (!rel.empty()) {
                const BlockId tb = addTrampoline(rel, dest);
                body.blocks[BlockId(bi)].terminator.target = tb;
            }
        }
    }

    rebuild_preds(body);
    body.phase = MirPhase::PostOwnership;
}

void register_core_passes(PassManager& pm) {
    PassInfo lattice;
    lattice.name = "ty_lattice";
    lattice.policy = PassPolicy::Required;
    lattice.run = pass_ty_lattice;
    pm.add(lattice);

    PassInfo inl;
    inl.name = "inline";
    inl.policy = PassPolicy::OptionalDefaultOn;
    inl.after = {"ty_lattice"};
    inl.run = pass_inline;
    pm.add(inl);

    PassInfo spec;
    spec.name = "specialize";
    spec.policy = PassPolicy::OptionalDefaultOn;
    spec.after = {"inline"};
    spec.run = pass_specialize;
    pm.add(spec);

    register_opt_passes(pm);

    PassInfo own;
    own.name = "ownership_elaborate";
    own.policy = PassPolicy::OptionalDefaultOff;
    own.after = {"ty_lattice"};
    own.run = pass_ownership_elaborate;
    pm.add(own);
}

}  // namespace qotc
