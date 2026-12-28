#include "qot/verify.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <numeric>
#include <random>
#include <set>
#include <sstream>
#include <string>

#include "qot/nonheap.h"

namespace qotc {
namespace {

struct VerifyCtx {
    const Body& body;
    MirPhase phase;
    const VerifyOptions& opts;
    std::vector<VerifyError> errors;

    void err(uint32_t block, const std::string& msg) {
        errors.push_back(VerifyError{block, msg});
    }
};

std::string place_label(Place p) {
    if (!p.local.valid()) return "_";
    std::string s = "l" + std::to_string(p.local.value);
    if (p.has_projections()) s += "[...]";
    return s;
}

bool stmt_allows_any(const Statement& s) {
    if (s.op == Op::Assign) return op_info(s.rvalue.op).allows_any;
    return op_info(s.op).allows_any;
}

void check_place(VerifyCtx& ctx, uint32_t bi, Place p, const char* what) {
    if (!p.valid()) {
        ctx.err(bi, std::string(what) + " 引用了无效 Place(_)");
        return;
    }
    const uint32_t nloc = ctx.body.locals.len();
    if (p.local.index() >= nloc) {
        ctx.err(bi, std::string(what) + " 引用越界 local l" + std::to_string(p.local.value) +
                        "（locals=" + std::to_string(nloc) + "）");
        return;
    }
    if (p.proj_len != 0) {
        const size_t nproj = ctx.body.projections.size();
        if (p.proj_off > nproj || p.proj_len > nproj - p.proj_off) {
            ctx.err(bi, std::string(what) + " 的投影切片越界（place l" +
                            std::to_string(p.local.value) + " proj_off=" +
                            std::to_string(p.proj_off) + " len=" + std::to_string(p.proj_len) + "）");
        }
    }
}

void check_operand_range(VerifyCtx& ctx, uint32_t bi, const char* what, OperandRange r) {
    const size_t n = ctx.body.operand_pool.size();
    if (r.off > n || r.n > n - r.off) {
        ctx.err(bi, std::string(what) + " 操作数池切片越界（off=" + std::to_string(r.off) +
                        " n=" + std::to_string(r.n) + " pool=" + std::to_string(n) + "）");
    }
}

void check_const_id(VerifyCtx& ctx, uint32_t bi, ConstId id, const char* what) {
    if (!id.valid() || id.index() >= ctx.body.consts.len()) {
        ctx.err(bi, std::string(what) + " 引用无效常量 c" + std::to_string(id.value));
    }
}

// ---------------------------------------------------------------- SSA 检查
struct DefPos {
    BlockId block{};
    uint32_t stmt_idx = 0;
    bool is_term = false;
};

void check_ssa(VerifyCtx& ctx, const std::vector<std::vector<BlockId>>& succ) {
    const Body& body = ctx.body;
    const uint32_t n = body.blocks.len();
    const uint32_t words = (n + 63) / 64;
    std::vector<uint32_t> rank;
    std::vector<BlockId> rpo = compute_rpo(body, &rank);
    std::vector<uint8_t> reachable(n, 0);
    for (BlockId b : rpo) reachable[b.index()] = 1;

    auto hasBit = [&](const std::vector<uint64_t>& bs, uint32_t bit) {
        return (bs[bit / 64] >> (bit % 64)) & 1u;
    };
    auto setBit = [](std::vector<uint64_t>& bs, uint32_t bit) {
        bs[bit / 64] |= (uint64_t(1) << (bit % 64));
    };

    // 支配集合迭代
    std::vector<std::vector<uint64_t>> dom(n, std::vector<uint64_t>(words, 0));
    std::vector<std::vector<BlockId>> preds(n);
    for (uint32_t bi = 0; bi < n; ++bi) {
        if (!reachable[bi]) continue;
        for (BlockId s : succ[bi]) {
            if (s.valid() && s.index() < n) preds[s.index()].push_back(BlockId(bi));
        }
    }
    for (uint32_t bi = 0; bi < n; ++bi) {
        if (reachable[bi]) {
            std::fill(dom[bi].begin(), dom[bi].end(), ~uint64_t(0));
        }
    }
    const BlockId entry = Body::entry();
    std::fill(dom[entry.index()].begin(), dom[entry.index()].end(), 0);
    setBit(dom[entry.index()], entry.index());
    bool changed = true;
    for (uint32_t iter = 0; changed && iter < n + 4; ++iter) {
        changed = false;
        for (uint32_t bi = 0; bi < n; ++bi) {
            if (!reachable[bi] || bi == entry.index()) continue;
            std::vector<uint64_t> nd(words, ~uint64_t(0));
            bool anyPred = false;
            for (BlockId p : preds[bi]) {
                if (!reachable[p.index()]) continue;
                if (!anyPred) {
                    nd = dom[p.index()];
                    anyPred = true;
                } else {
                    for (uint32_t w = 0; w < words; ++w) nd[w] &= dom[p.index()][w];
                }
            }
            if (!anyPred) std::fill(nd.begin(), nd.end(), 0);
            setBit(nd, bi);
            if (nd != dom[bi]) {
                dom[bi] = std::move(nd);
                changed = true;
            }
        }
    }

    // 收集定义
    const uint32_t nloc = body.locals.len();
    const uint32_t argc = body.arg_count;
    std::vector<uint8_t> has_def(nloc, 0);
    std::vector<DefPos> defs(nloc);
    auto is_arg_local = [&](uint32_t li) { return li >= 1 && li <= argc; };
    auto record_def = [&](uint32_t bi, uint32_t li, uint32_t si, bool is_term) {
        if (li >= nloc) return;
        if (is_arg_local(li)) {
            ctx.err(bi, "SSA 阶段参数 l" + std::to_string(li) + " 被重新定义");
            return;
        }
        if (has_def[li]) {
            ctx.err(bi, "SSA 阶段 l" + std::to_string(li) + " 被多次定义");
            return;
        }
        has_def[li] = 1;
        defs[li] = DefPos{BlockId(bi), si, is_term};
    };
    for (uint32_t bi = 0; bi < n; ++bi) {
        if (!reachable[bi]) continue;
        BlockId bid(bi);
        const BlockData& blk = body.blocks[bid];
        for (uint32_t si = 0; si < blk.statements.size(); ++si) {
            ops_for_each_def(blk.statements[si], body, [&](Place p) {
                if (p.local.valid()) record_def(bi, p.local.index(), si, false);
            });
        }
        ops_for_each_def(blk.terminator, body, [&](Place p) {
            if (p.local.valid()) record_def(bi, p.local.index(), (uint32_t)blk.statements.size(), true);
        });
    }

    auto check_use = [&](uint32_t bi, uint32_t li, uint32_t use_idx, bool use_is_term) {
        if (li >= nloc) return;
        if (!reachable[bi]) return;
        if (is_arg_local(li)) return;
        if (!has_def[li]) {
            ctx.err(bi, "SSA 阶段使用未定义的 l" + std::to_string(li));
            return;
        }
        const DefPos& d = defs[li];
        if (!reachable[d.block.index()] || !hasBit(dom[bi], d.block.index())) {
            ctx.err(bi, "SSA 阶段 l" + std::to_string(li) + " 的定义未支配其使用");
            return;
        }
        if (d.block.index() == bi) {
            if (d.is_term) {
                ctx.err(bi, "SSA 阶段 l" + std::to_string(li) + " 在终结符定义却更早被使用");
            } else if (use_is_term) {
                // 终结符使用在块内全部语句之后；只要定义在语句里就合法
            } else if (d.stmt_idx >= use_idx) {
                ctx.err(bi, "SSA 阶段 l" + std::to_string(li) + " 在同一块内先使用后定义");
            }
        }
    };
    for (uint32_t bi = 0; bi < n; ++bi) {
        if (!reachable[bi]) continue;
        BlockId bid(bi);
        const BlockData& blk = body.blocks[bid];
        const uint32_t term_use_idx = (uint32_t)blk.statements.size();
        for (uint32_t si = 0; si < blk.statements.size(); ++si) {
            const Statement& st = blk.statements[si];
            ops_for_each_use(st, body, [&](Place p) {
                if (p.local.valid()) check_use(bi, p.local.index(), si, false);
            });
            ops_for_each_escape(st, body, [&](Place p) {
                if (p.local.valid()) check_use(bi, p.local.index(), si, false);
            });
        }
        const Terminator& t = blk.terminator;
        ops_for_each_use(t, body, [&](Place p) {
            if (p.local.valid()) check_use(bi, p.local.index(), term_use_idx, true);
        });
        ops_for_each_escape(t, body, [&](Place p) {
            if (p.local.valid()) check_use(bi, p.local.index(), term_use_idx, true);
        });
    }
}

// ---------------------------------------------------------------- 资源守恒检查
void check_resources(VerifyCtx& ctx) {
    const Body& body = ctx.body;
    const uint32_t n = body.blocks.len();
    const uint32_t nloc = body.locals.len();
    std::vector<std::vector<uint8_t>> in_state;
    std::vector<uint8_t> reached(n, 0);
    std::set<std::string> reported;

    auto report = [&](uint32_t bi, const std::string& msg) {
        std::string key = std::to_string(bi) + "|" + msg;
        if (reported.insert(key).second) ctx.err(bi, msg);
    };
    auto ty_of = [&](LocalId l) -> Ty {
        if (!l.valid() || l.index() >= nloc) return nullptr;
        return body.locals[l].ty;
    };
    auto lname = [](LocalId l) { return "l" + std::to_string(l.value); };

    // 第 10 轮：与 ownership_elaborate 共用同一份静态「动态域非堆」分类。
    // 被证明恒为非堆标量的动态局部不承担所有权义务；若该局部仍出现 Retain/
    // Release/Drop/Trace，直接报错（拒绝 pass 与验证器分类不一致/漏改）。
    const std::vector<uint8_t> nhClass = classify_dynamic_nonheap(body, ctx.opts.module);
    auto isNoHeapLocal = [&](LocalId l) -> bool {
        return l.valid() && l.index() < nloc && l.index() < nhClass.size() &&
               nhClass[l.index()] >= 1 && ty_is_dynamic_rc(ty_of(l));
    };
    auto needsOwn = [&](LocalId l) -> bool {
        return !isNoHeapLocal(l) && ty_needs_ownership(ty_of(l));
    };

    std::vector<uint8_t> init(nloc, 0);  // 0=Uninit, 1=Owned, 2=Conflict
    for (uint32_t i = 1; i <= body.arg_count && i < nloc; ++i) {
        if (needsOwn(LocalId(i))) init[i] = 1;
    }
    in_state.assign(n, std::vector<uint8_t>(nloc, 0));
    in_state[Body::entry().index()] = init;
    reached[Body::entry().index()] = 1;

    std::deque<uint32_t> queue;
    std::vector<uint8_t> inq(n, 0);
    queue.push_back(Body::entry().index());
    inq[Body::entry().index()] = 1;

    auto any_owned = [&](const std::vector<uint8_t>& st, LocalId except) {
        for (uint32_t i = 0; i < nloc; ++i) {
            if (except.valid() && except.index() == i) continue;
            if (st[i] == 1) return true;
        }
        return false;
    };

    auto merge_into = [&](uint32_t from_bi, BlockId succ, const std::vector<uint8_t>& st) {
        if (!succ.valid() || succ.index() >= n) return;
        uint32_t si = succ.index();
        if (!reached[si]) {
            reached[si] = 1;
            in_state[si] = st;
            if (!inq[si]) {
                inq[si] = 1;
                queue.push_back(si);
            }
            return;
        }
        bool changed = false;
        for (uint32_t li = 0; li < nloc; ++li) {
            uint8_t a = in_state[si][li];
            uint8_t b = st[li];
            if (a == b) continue;
            if (a == 2) continue;
            in_state[si][li] = 2;
            report(si, "控制流汇合处 l" + std::to_string(li) +
                        " 的所有权状态不一致（需在汇合前统一清理/移动状态）");
            changed = true;
        }
        (void)from_bi;
        if (changed && !inq[si]) {
            inq[si] = 1;
            queue.push_back(si);
        }
    };

    uint64_t steps = 0;
    while (!queue.empty()) {
        if (++steps > (1ull << 20)) {
            ctx.err(UINT32_MAX, "资源守恒分析不收敛（超出迭代上限）");
            return;
        }
        uint32_t bi = queue.front();
        queue.pop_front();
        inq[bi] = 0;
        std::vector<uint8_t> st = in_state[bi];
        const BlockData& blk = body.blocks[BlockId(bi)];

        for (uint32_t si = 0; si < blk.statements.size(); ++si) {
            const Statement& s = blk.statements[si];
            if (s.op == Op::Retain || s.op == Op::Trace) {
                Place p = s.place;
                Ty ty = ty_of(p.local);
                if (isNoHeapLocal(p.local)) {
                    report(bi, std::string(s.op == Op::Retain ? "Retain" : "Trace") +
                                   " 作用于静态非堆局部 " + lname(p.local) + "（所有权义务为空）");
                } else if (!ty_is_dynamic_rc(ty)) {
                    report(bi, std::string(s.op == Op::Retain ? "Retain" : "Trace") +
                                    " 只能作用于动态域(Any/Top)，" + place_label(p) + " 类型为 " +
                                    ty_to_string(ty));
                } else if (p.local.index() < nloc) {
                    uint8_t& v = st[p.local.index()];
                    if (v == 0) {
                        report(bi, std::string(s.op == Op::Retain ? "Retain" : "Trace") +
                                        " 作用于未持有资源的 " + lname(p.local));
                    }
                }
            } else if (s.op == Op::Release) {
                Place p = s.place;
                Ty ty = ty_of(p.local);
                if (isNoHeapLocal(p.local)) {
                    report(bi, "Release 作用于静态非堆局部 " + lname(p.local) + "（所有权义务为空）");
                } else if (!ty_is_dynamic_rc(ty)) {
                    report(bi, "Release 只能作用于动态域(Any/Top)，" + place_label(p) +
                                    " 类型为 " + ty_to_string(ty) + "（应使用 Drop）");
                } else if (p.local.index() < nloc) {
                    uint8_t& v = st[p.local.index()];
                    if (v == 0) {
                        report(bi, "Release 作用于未持有/已释放的 " + lname(p.local));
                    } else if (v == 1) {
                        v = 0;
                    }
                }
            } else if (s.op == Op::Drop) {
                Place p = s.place;
                Ty ty = ty_of(p.local);
                if (isNoHeapLocal(p.local)) {
                    report(bi, "Drop 作用于静态非堆局部 " + lname(p.local) + "（所有权义务为空）");
                } else if (!ty_is_typed_heap_object(ty)) {
                    report(bi, "Drop 只能作用于可鉴符静态域对象，但 " + place_label(p) +
                                    " 类型为 " + ty_to_string(ty) + "（动态域应使用 Release）");
                } else if (p.local.index() < nloc) {
                    uint8_t& v = st[p.local.index()];
                    if (v == 0) {
                        report(bi, "Drop 作用于未持有/已释放的 " + lname(p.local));
                    } else if (v == 1) {
                        v = 0;
                    }
                }
            } else if (s.op == Op::SetDiscriminant || s.op == Op::Nop ||
                       s.op == Op::ArenaPush || s.op == Op::ArenaReset ||
                       s.op == Op::TryEnter || s.op == Op::TryLeave) {
                // 无所有权状态转移
            } else if (s.op == Op::Assign) {
                const Rvalue& rv = s.rvalue;
                // 读取操作数：拥有资源的类型必须处于 Owned 状态
                ops_for_each_use(s, body, [&](Place p) {
                    if (!p.local.valid() || p.local.index() >= nloc) return;
                    if (needsOwn(p.local) && st[p.local.index()] == 0) {
                        report(bi, "读取未持有资源的 " + lname(p.local));
                    }
                });
                if (rv.op == Op::Move && rv.a.local.valid() && rv.a.local.index() < nloc) {
                    if (needsOwn(rv.a.local) && st[rv.a.local.index()] == 1) {
                        st[rv.a.local.index()] = 0;
                    }
                }
                if (s.place.local.valid() && s.place.local.index() < nloc) {
                    if (needsOwn(s.place.local)) {
                        uint8_t& dref = st[s.place.local.index()];
                        if (dref == 1) {
                            report(bi, "赋值覆盖仍持有资源的 " + lname(s.place.local) +
                                            "（缺少 Release/Drop）");
                        } else if (dref == 0) {
                            dref = 1;
                        }
                    }
                }
            } else {
                report(bi, std::string("资源分析遇到未知语句 opcode: ") + op_name(s.op));
            }
        }

        const Terminator& t = blk.terminator;
        std::vector<uint8_t> st_normal = st;
        std::vector<uint8_t> st_unwind = st;
        switch (t.op) {
            case Op::Goto:
                break;
            case Op::SwitchInt: {
                if (t.place.local.valid() && t.place.local.index() < nloc) {
                    if (needsOwn(t.place.local) && st[t.place.local.index()] == 0) {
                        report(bi, "SwitchInt 读取未持有资源的 " + lname(t.place.local));
                    }
                }
                break;
            }
            case Op::Return: {
                LocalId ret = t.place.local;
                if (ret.valid() && ret.index() < nloc && needsOwn(ret)) {
                    if (st[ret.index()] == 0) {
                        report(bi, "Return 返回未持有资源的 " + lname(ret));
                    }
                }
                for (uint32_t li = 0; li < nloc; ++li) {
                    if (st[li] != 1) continue;
                    if (!needsOwn(LocalId(li))) continue;
                    if (ret.valid() && ret.index() == li) continue;
                    report(bi, "Return 时 l" + std::to_string(li) + " 仍持有资源未释放");
                }
                break;
            }
            case Op::Throw: {
                LocalId exc = t.place.local;
                if (exc.valid() && exc.index() < nloc && needsOwn(exc)) {
                    if (st[exc.index()] == 0) {
                        report(bi, "Throw 抛出未持有资源的 " + lname(exc));
                    }
                }
                // 含 TryEnter 的函数：cleanup 转发链上有意保留 landing 之前已持有的
                // 资源供 catch 使用（ownership_elaborate 的 keep 集），不在此处判泄漏。
                bool hasTry = false;
                for (uint32_t k = 0; k < body.blocks.len(); ++k) {
                    for (const Statement& ss : body.blocks[BlockId(k)].statements) {
                        if (ss.op == Op::TryEnter) { hasTry = true; break; }
                    }
                    if (hasTry) break;
                }
                if (!t.unwind.valid() && !hasTry) {
                    for (uint32_t li = 0; li < nloc; ++li) {
                        if (st[li] != 1) continue;
                        if (!needsOwn(LocalId(li))) continue;
                        if (exc.valid() && exc.index() == li) continue;  // 异常值转移给 handler
                        report(bi, "Throw 时 l" + std::to_string(li) + " 仍持有资源未释放");
                    }
                }
                break;
            }
            case Op::Call: {
                LocalId dst = t.place.local;
                if (dst.valid() && dst.index() < nloc && needsOwn(dst)) {
                    if (st[dst.index()] == 1) {
                        report(bi, "Call 目标 " + lname(dst) + " 覆盖仍持有资源的局部变量");
                    } else if (st[dst.index()] == 0) {
                        st_normal[dst.index()] = 1;
                    }
                    st_unwind[dst.index()] = st[dst.index()];
                }
                if (!t.unwind.valid() && op_has_effect(t.op, RES_MAY_UNWIND)) {
                    if (any_owned(st, LocalId())) {
                        report(bi, "Call 可能抛出且存在活跃拥有资源，但缺少 unwind cleanup 边");
                    }
                }
                break;
            }
            case Op::DropTerm: {
                Place p = t.place;
                Ty ty = ty_of(p.local);
                if (!ty_is_typed_heap_object(ty)) {
                    report(bi, "DropTerm 只能作用于可鉴符静态域对象，但 " + place_label(p) +
                                    " 类型为 " + ty_to_string(ty));
                } else if (p.local.index() < nloc) {
                    uint8_t& v = st_normal[p.local.index()];
                    if (v == 0) {
                        report(bi, "DropTerm 作用于未持有/已释放的 " + lname(p.local));
                    } else if (v == 1) {
                        v = 0;
                    }
                }
                if (!t.unwind.valid() && op_has_effect(t.op, RES_MAY_UNWIND)) {
                    if (any_owned(st_normal, LocalId())) {
                        report(bi, "DropTerm 可能展开且仍有活跃资源，但缺少 unwind cleanup 边");
                    }
                }
                break;
            }
            case Op::Unreachable:
                break;
            default:
                report(bi, std::string("资源分析遇到未知终结符 opcode: ") + op_name(t.op));
                break;
        }

        if (t.op == Op::Return || t.op == Op::Throw || t.op == Op::Unreachable) {
            if (t.op == Op::Throw && t.unwind.valid()) {
                // cleanup 链继续；状态原样传给 cleanup 块
                ops_for_each_successor(t, body, [&](BlockId succ, EdgeKind kind) {
                    if (kind == EdgeKind::Unwind) merge_into(bi, succ, st_unwind);
                });
            }
            continue;
        }
        ops_for_each_successor(t, body, [&](BlockId succ, EdgeKind kind) {
            if (t.op == Op::Call && kind == EdgeKind::Unwind) {
                merge_into(bi, succ, st_unwind);
            } else if (t.op == Op::DropTerm && kind == EdgeKind::Unwind) {
                merge_into(bi, succ, st_unwind);
            } else {
                merge_into(bi, succ, st_normal);
            }
        });
    }
}

}  // namespace

VerifyResult verify_body(const Body& body, const std::string& pass_name, MirPhase phase,
                         DiagCtxt* diag, VerifyOptions opts) {
    VerifyCtx ctx{body, phase, opts, {}};
    const uint32_t n = body.blocks.len();
    const uint32_t nloc = body.locals.len();

    if (n == 0) {
        ctx.err(UINT32_MAX, "函数没有基本块（缺少 entry bb0）");
    }
    if (nloc < 1 + body.arg_count) {
        ctx.err(UINT32_MAX, "locals 数量不足：至少需要 1(返回值槽)+arg_count(" +
                                std::to_string(body.arg_count) + ")，实际 " +
                                std::to_string(nloc));
    }

    // ---- 局部声明与 QOT-Ty 合法性
    {
        std::vector<uint32_t> lo(nloc);
        std::iota(lo.begin(), lo.end(), 0);
        if (opts.shuffle_seed != 0) {
            std::mt19937 rng(opts.shuffle_seed);
            std::shuffle(lo.begin(), lo.end(), rng);
        }
        uint32_t arg_flags = 0;
        for (uint32_t li : lo) {
            const LocalDecl& d = body.locals[LocalId(li)];
            if (d.ty == nullptr) {
                ctx.err(UINT32_MAX, "l" + std::to_string(li) + " 缺少类型声明");
            } else if (opts.types && !opts.types->owns(d.ty)) {
                ctx.err(UINT32_MAX, "l" + std::to_string(li) + " 的类型不在 QOT-Ty interner 中: " +
                                        ty_to_string(d.ty));
            }
            if (d.is_arg) arg_flags++;
        }
        if (arg_flags != body.arg_count) {
            ctx.err(UINT32_MAX, "is_arg 标记数量(" + std::to_string(arg_flags) +
                                    ") 与 arg_count(" + std::to_string(body.arg_count) + ") 不一致");
        }
        for (uint32_t li = 0; li < nloc; ++li) {
            bool should_arg = li >= 1 && li <= body.arg_count;
            if (body.locals[LocalId(li)].is_arg != should_arg) {
                ctx.err(UINT32_MAX, "l" + std::to_string(li) + " 的 is_arg 标记与参数槽布局(1..argc)不一致");
            }
        }
    }

    // ---- 逐块结构检查 + 收集后继
    std::vector<std::vector<BlockId>> succ(n);
    {
        std::vector<uint32_t> order(n);
        std::iota(order.begin(), order.end(), 0);
        if (opts.shuffle_seed != 0) {
            std::mt19937 rng(opts.shuffle_seed ^ 0x9e3779b9u);
            std::shuffle(order.begin(), order.end(), rng);
        }
        for (uint32_t bi : order) {
            BlockId bid(bi);
            const BlockData& blk = body.blocks[bid];
            for (const Statement& s : blk.statements) {
                const OpInfo& info = op_info(s.op);
                if (info.category != OpCategory::Stmt) {
                    ctx.err(bi, std::string("语句列表出现非 stmt 类别 opcode: ") + op_name(s.op));
                    continue;
                }
                if (s.op == Op::Assign) {
                    const OpInfo& rinfo = op_info(s.rvalue.op);
                    if (rinfo.category != OpCategory::Rvalue) {
                        ctx.err(bi, std::string("Assign 的 rvalue 类别非法: ") + op_name(s.rvalue.op));
                    }
                    if (s.rvalue.result_ty != nullptr && opts.types &&
                        !opts.types->owns(s.rvalue.result_ty)) {
                        ctx.err(bi, std::string("rvalue 结果类型不在 QOT-Ty interner 中: ") +
                                        ty_to_string(s.rvalue.result_ty));
                    }
                    check_operand_range(ctx, bi, "rvalue.operands", s.rvalue.operands);
                    if (s.rvalue.op == Op::Const) {
                        check_const_id(ctx, bi, s.rvalue.constant, "Assign");
                    }
                }
                ops_for_each_place(s, body, [&](Place p) {
                    check_place(ctx, bi, p, op_name(s.op));
                });
                if (opts.types && !stmt_allows_any(s)) {
                    ops_for_each_place(s, body, [&](Place p) {
                        if (!p.local.valid() || p.local.index() >= nloc) return;
                        Ty ty = body.locals[p.local].ty;
                        if (!ty_allows_typed_only(ty)) {
                            ctx.err(bi, std::string("opcode ") + op_name(s.op) +
                                            " 要求具体类型，但 " + place_label(p) +
                                            " 类型为 " + ty_to_string(ty));
                        }
                    });
                }
            }
            const Terminator& t = blk.terminator;
            const OpInfo& tinfo = op_info(t.op);
            if (tinfo.category != OpCategory::Term) {
                ctx.err(bi, std::string("终结符位置出现非 term 类别 opcode: ") + op_name(t.op));
            } else {
                check_operand_range(ctx, bi, "terminator.operands", t.operands);
                ops_for_each_place(t, body, [&](Place p) {
                    if (!p.valid()) {
                        // 允许 void Call 的目标 / void Return 的返回值 / Throw 的 rethrow 缺省
                        if ((t.op == Op::Call || t.op == Op::Return || t.op == Op::Throw) &&
                            p.local == t.place.local)
                            return;
                        check_place(ctx, bi, p, op_name(t.op));
                        return;
                    }
                    check_place(ctx, bi, p, op_name(t.op));
                });
                if (opts.types && !tinfo.allows_any) {
                    ops_for_each_place(t, body, [&](Place p) {
                        if (!p.local.valid() || p.local.index() >= nloc) return;
                        Ty ty = body.locals[p.local].ty;
                        if (!ty_allows_typed_only(ty)) {
                            ctx.err(bi, std::string("opcode ") + op_name(t.op) +
                                            " 要求具体类型，但 " + place_label(p) +
                                            " 类型为 " + ty_to_string(ty));
                        }
                    });
                }
                // 目标字段须与 ops.def 声明一致
                const uint16_t req = tinfo.required_targets;
                const uint16_t opt = tinfo.optional_targets;
                const uint16_t all = req | opt;
                if ((req & TB_TARGET) && !t.target.valid()) {
                    ctx.err(bi, std::string("终结符 ") + op_name(t.op) + " 缺少必需 target");
                }
                if (!(all & TB_TARGET) && t.target.valid()) {
                    ctx.err(bi, std::string("终结符 ") + op_name(t.op) + " 存在多余 target 字段");
                }
                if (!(all & TB_UNWIND) && t.unwind.valid()) {
                    ctx.err(bi, std::string("终结符 ") + op_name(t.op) + " 存在多余 unwind 字段");
                }
                if (all & TB_CASES) {
                    const size_t ncase = body.switch_cases.size();
                    if (t.cases_off > ncase || t.cases_n > ncase - t.cases_off) {
                        ctx.err(bi, std::string("终结符 ") + op_name(t.op) + " 的 switch case 切片越界");
                    } else if ((req & TB_CASES) && t.cases_n == 0) {
                        ctx.err(bi, std::string("终结符 ") + op_name(t.op) + " 缺少 case");
                    } else {
                        for (uint32_t ci = 0; ci < t.cases_n; ++ci) {
                            const SwitchCase& sc = body.switch_cases[t.cases_off + ci];
                            check_const_id(ctx, bi, sc.value, "SwitchInt case");
                            if (!sc.target.valid() || sc.target.index() >= n) {
                                ctx.err(bi, "SwitchInt case 目标非法 bb" + std::to_string(sc.target.value));
                            }
                        }
                    }
                } else if (t.cases_n != 0) {
                    ctx.err(bi, std::string("终结符 ") + op_name(t.op) + " 存在多余 cases 字段");
                }
                if ((req & TB_OTHERWISE) && !t.otherwise.valid()) {
                    ctx.err(bi, std::string("终结符 ") + op_name(t.op) + " 缺少必需 otherwise");
                }
                if (!(all & TB_OTHERWISE) && t.otherwise.valid()) {
                    ctx.err(bi, std::string("终结符 ") + op_name(t.op) + " 存在多余 otherwise 字段");
                }
                if (t.op == Op::Call && !t.callee.valid()) {
                    ctx.err(bi, "Call 缺少有效 callee");
                }
            }

            // 后继目标校验与收集
            ops_for_each_successor(t, body, [&](BlockId target, EdgeKind) {
                if (!target.valid() || target.index() >= n) {
                    ctx.err(bi, "后继目标越界 bb" + std::to_string(target.value) +
                                    "（blocks=" + std::to_string(n) + "）");
                    return;
                }
                if (target == Body::entry()) {
                    ctx.err(bi, "START(bb0) 不可被跳入");
                }
                succ[bi].push_back(target);
            });

            // ownership_elaborate 之前禁止出现所有权指令
            if (phase == MirPhase::PreOwnership) {
                auto checkStmt = [&](const Statement& s) {
                    switch (s.op) {
                        case Op::Retain:
                        case Op::Release:
                        case Op::Drop:
                        case Op::Trace:
                            ctx.err(bi, std::string("ownership_elaborate 之前出现所有权语句 ") +
                                            op_name(s.op));
                            break;
                        default:
                            break;
                    }
                };
                for (const Statement& s : blk.statements) checkStmt(s);
                if (t.op == Op::DropTerm) {
                    ctx.err(bi, "ownership_elaborate 之前出现 DropTerm 终结符");
                }
            }
        }
    }

    // ---- 前驱缓存与 CFG 双向一致
    if (n > 0) {
        std::vector<std::vector<BlockId>> computed_preds(n);
        for (uint32_t bi = 0; bi < n; ++bi) {
            for (BlockId s : succ[bi]) {
                if (s.valid() && s.index() < n) computed_preds[s.index()].push_back(BlockId(bi));
            }
        }
        if (body.preds.size() != n) {
            ctx.err(UINT32_MAX, "preds 缓存大小(" + std::to_string(body.preds.size()) +
                                    ") 与块数(" + std::to_string(n) + ") 不一致");
        } else {
            for (uint32_t bi = 0; bi < n; ++bi) {
                std::vector<BlockId> want = computed_preds[bi];
                std::vector<BlockId> got = body.preds[bi];
                std::sort(want.begin(), want.end());
                std::sort(got.begin(), got.end());
                if (want != got) {
                    ctx.err(bi, "preds 缓存与该块实际前驱不一致（需通过 CfgEditor/rebuild_preds 更新）");
                }
                for (BlockId p : got) {
                    if (!p.valid() || p.index() >= n) {
                        ctx.err(bi, "preds 缓存包含越界块号 bb" + std::to_string(p.value));
                    }
                }
            }
        }
    }

    // 结构/类型有错时不再做依赖索引合法性的语义分析（避免级联崩溃）
    if (ctx.errors.empty()) {
        if (phase == MirPhase::Ssa) {
            check_ssa(ctx, succ);
        }
        if (phase != MirPhase::PreOwnership) {
            check_resources(ctx);
        }
    }

    VerifyResult result;
    result.errors = std::move(ctx.errors);
    if (!result.ok() && diag != nullptr) {
        std::ostringstream detail;
        for (size_t i = 0; i < result.errors.size() && i < 4; ++i) {
            if (i) detail << "; ";
            if (result.errors[i].block != UINT32_MAX)
                detail << "bb" << result.errors[i].block << ": ";
            detail << result.errors[i].message;
        }
        if (result.errors.size() > 4) {
            detail << "; ... 共 " << result.errors.size() << " 条";
        }
        std::string label = "func#" + std::to_string(body.func.value);
        diag->emit_ice(pass_name, label, detail.str(),
                       opts.include_mir_dump ? dump_body(body) : "");
    }
    return result;
}

}  // namespace qotc
