// inline pass（Go `inline/inl.go:48-61` 预算模型，设计 §6.3）：
//   * 80 节点、call 57、param-call 17、大函数降 20；
//   * 仅内联无异常着陆的纯 PreOwnership 小函数；递归/互递归不内联，无需快照回滚；
//   * 内联发生在 ownership_elaborate 之前，PassManager 每 pass 后强制 verify_body。
#include "qot/pass_inline.h"

#include "qot/mir_module.h"

#include <unordered_set>
#include <vector>

namespace qotc {
namespace {

constexpr uint32_t kInlineBudgetNodes = 80;
constexpr uint32_t kInlineBudgetCalls = 57;
constexpr uint32_t kInlineBudgetParamCalls = 17;
// 迭代展开调用链的上限与调用体总量上限（防止链式/互递归内联爆炸）。
constexpr uint32_t kInlineMaxIterations = 8;
constexpr uint32_t kInlineMaxBodyNodes = 4000;

struct Cost {
    uint32_t nodes = 0;
    uint32_t calls = 0;
    uint32_t paramCalls = 0;
    bool hasTry = false;
};

Cost costOf(const Body& b) {
    Cost c;
    for (uint32_t bi = 0; bi < b.blocks.len(); ++bi) {
        const BlockData& blk = b.blocks[BlockId(bi)];
        c.nodes += static_cast<uint32_t>(blk.statements.size()) + 1;
        if (blk.terminator.op == Op::Call) {
            ++c.calls;
            for (uint32_t k = 0; k < blk.terminator.operands.n; ++k) {
                const uint32_t idx = blk.terminator.operands.off + k;
                if (idx >= b.operand_pool.size()) break;
                const Place p = b.operand_pool[idx];
                if (p.valid() && p.local.index() < b.locals.len() &&
                    b.locals[p.local].is_arg)
                    ++c.paramCalls;
            }
        }
        for (const Statement& s : blk.statements) {
            if (s.op == Op::TryEnter || s.op == Op::TryLeave) c.hasTry = true;
        }
    }
    return c;
}

bool eligible(const FuncDecl& callee, const Body& caller, const Terminator& t,
              const std::unordered_set<uint32_t>& inlined) {
    if (callee.is_builtin || callee.is_extern) return false;
    if (callee.body.func == caller.func) return false;  // 直接自递归不内联
    if (inlined.count(callee.body.func.value)) return false;  // 同一被调者不重复内联（阻断互递归）
    if (callee.body.phase != caller.phase) return false;
    if (callee.body.blocks.len() == 0) return false;
    if (callee.sig.params.size() != t.operands.n) return false;
    if (t.place.valid() && t.place.has_projections()) return false;
    if (t.unwind.valid()) return false;  // 有 unwind 边的 Call 属于 PostOwnership
    for (uint32_t k = 0; k < t.operands.n; ++k) {
        const uint32_t idx = t.operands.off + k;
        if (idx >= caller.operand_pool.size()) return false;
        if (caller.operand_pool[idx].has_projections()) return false;
    }
    const Cost c = costOf(callee.body);
    if (c.hasTry) return false;
    if (c.nodes > kInlineBudgetNodes) return false;
    if (c.calls > kInlineBudgetCalls) return false;
    if (c.paramCalls > kInlineBudgetParamCalls) return false;
    return true;
}

struct InlineMap {
    std::vector<LocalId> locals;
    std::vector<BlockId> blocks;
    std::vector<ConstId> consts;
    uint32_t projBase = 0;
    uint32_t operandsBase = 0;
    uint32_t casesBase = 0;
};

Place mapPlace(const InlineMap& m, Place p) {
    if (!p.valid()) return p;
    Place out = p;
    out.local = m.locals[p.local.index()];
    if (p.proj_len) out.proj_off += m.projBase;
    return out;
}

void inlineCall(Body& body, BlockId callBlock, const Terminator& t, const FuncDecl& callee) {
    const Body& cb = callee.body;
    InlineMap m;
    m.locals.resize(cb.locals.len());
    m.blocks.resize(cb.blocks.len());

    // 局部变量映射：local0=调用结果槽，1..argc=实参 Place，其余新增局部
    if (t.place.valid()) {
        m.locals[0] = t.place.local;
    } else {
        LocalDecl d;
        d.ty = callee.sig.ret ? callee.sig.ret : body.locals[Body::return_local()].ty;
        m.locals[0] = body.locals.push(d);
    }
    for (uint32_t i = 0; i < callee.sig.params.size(); ++i) {
        const uint32_t idx = t.operands.off + i;
        if (idx >= body.operand_pool.size()) return;
        m.locals[1 + i] = body.operand_pool[idx].local;
    }
    for (uint32_t li = 1 + static_cast<uint32_t>(callee.sig.params.size());
         li < cb.locals.len(); ++li) {
        m.locals[li] = body.locals.push(cb.locals[LocalId(li)]);
    }
    for (uint32_t bi = 0; bi < cb.blocks.len(); ++bi) {
        m.blocks[bi] = body.blocks.push(BlockData{});
        body.preds.emplace_back();
    }
    m.consts.resize(cb.consts.len());
    for (uint32_t ci = 0; ci < cb.consts.len(); ++ci)
        m.consts[ci] = body.consts.push(cb.consts[ConstId(ci)]);
    m.projBase = static_cast<uint32_t>(body.projections.size());
    for (const Projection& pr : cb.projections) body.projections.push_back(pr);
    m.operandsBase = static_cast<uint32_t>(body.operand_pool.size());
    for (const Place& p : cb.operand_pool) body.operand_pool.push_back(mapPlace(m, p));
    m.casesBase = static_cast<uint32_t>(body.switch_cases.size());
    for (const SwitchCase& sc : cb.switch_cases) {
        SwitchCase n = sc;
        n.value = m.consts[sc.value.index()];
        if (sc.target.valid() && sc.target.index() < m.blocks.size())
            n.target = m.blocks[sc.target.index()];
        body.switch_cases.push_back(n);
    }

    auto mapBlock = [&](BlockId b) -> BlockId {
        return b.valid() && b.index() < m.blocks.size() ? m.blocks[b.index()] : BlockId{};
    };

    for (uint32_t bi = 0; bi < cb.blocks.len(); ++bi) {
        const BlockData& src = cb.blocks[BlockId(bi)];
        BlockData& dst = body.blocks[m.blocks[bi]];
        dst.span = src.span;
        dst.statements.reserve(src.statements.size() + 1);
        for (const Statement& ss : src.statements) {
            Statement ds = ss;
            ds.place = mapPlace(m, ss.place);
            ds.rvalue.a = mapPlace(m, ss.rvalue.a);
            ds.rvalue.b = mapPlace(m, ss.rvalue.b);
            if (ss.rvalue.constant.valid() && ss.rvalue.constant.index() < m.consts.size())
                ds.rvalue.constant = m.consts[ss.rvalue.constant.index()];
            if (ss.rvalue.operands.n)
                ds.rvalue.operands.off += m.operandsBase;
            dst.statements.push_back(std::move(ds));
        }
        const Terminator& st = src.terminator;
        Terminator dt = st;
        dt.place = mapPlace(m, st.place);
        if (st.operands.n) dt.operands.off += m.operandsBase;
        dt.target = mapBlock(st.target);
        dt.unwind = mapBlock(st.unwind);
        dt.otherwise = mapBlock(st.otherwise);
        if (st.cases_n) dt.cases_off += m.casesBase;
        dst.terminator = dt;
        if (st.op == Op::Return) {
            // 返回转成「拷贝返回值到调用结果槽 + Goto 正常后继」
            Statement cp;
            cp.op = Op::Assign;
            cp.place = Place::of(m.locals[0]);
            cp.rvalue.op = Op::Copy;
            cp.rvalue.a = mapPlace(m, st.place);
            cp.rvalue.result_ty = st.place.valid() ? cb.locals[st.place.local].ty
                                                   : (callee.sig.ret ? callee.sig.ret : nullptr);
            dst.statements.push_back(std::move(cp));
            Terminator g;
            g.op = Op::Goto;
            g.target = t.target;
            g.span = st.span;
            dst.terminator = g;
        }
    }
    Terminator g;
    g.op = Op::Goto;
    g.target = m.blocks[Body::entry().index()];
    g.span = t.span;
    body.blocks[callBlock].terminator = g;
}

}  // namespace

void pass_inline(PassContext& ctx, Body& body) {
    if (!ctx.module || body.phase != MirPhase::PreOwnership) return;
    // 迭代展开调用链：每轮重扫全部 Call，直至不动点或达迭代/体量上限。
    // 用 inlined 集合禁止同一被调者重复内联（含互递归），无需快照回滚。
    std::unordered_set<uint32_t> inlined;
    inlined.insert(body.func.value);
    for (uint32_t iter = 0; iter < kInlineMaxIterations; ++iter) {
        const uint32_t nblk = body.blocks.len();
        bool changed = false;
        for (uint32_t bi = 0; bi < nblk; ++bi) {
            const Terminator t = body.blocks[BlockId(bi)].terminator;
            if (t.op != Op::Call || !t.callee.valid() ||
                t.callee.index() >= ctx.module->count())
                continue;
            const FuncDecl& callee = ctx.module->func(t.callee);
            if (!eligible(callee, body, t, inlined)) continue;
            const Cost cc = costOf(callee.body);
            if (costOf(body).nodes + cc.nodes > kInlineMaxBodyNodes) continue;
            inlineCall(body, BlockId(bi), t, callee);
            inlined.insert(callee.body.func.value);
            changed = true;
            if (costOf(body).nodes > kInlineMaxBodyNodes) break;
        }
        if (!changed) break;
    }
    rebuild_preds(body);
}

}  // namespace qotc
