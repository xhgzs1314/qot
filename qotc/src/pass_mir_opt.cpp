// QOT-MIR 块内小优化：simplify / copyprop / cse / deadcode。
// 全部在 PreOwnership 阶段运行（ownership_elaborate 之前），每步后由
// PassManager 强制 verify_body 校验不变量。
#include "qot/pass_opt.h"

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "qot/mir_ops.h"

namespace qotc {
namespace {

void requirePre(const char* name, Body& body) {
    if (body.phase != MirPhase::PreOwnership)
        throw MirError(std::string(name) + ": 仅支持 PreOwnership 阶段（须在 ownership_elaborate 之前）");
}

inline bool isTemp(const Body& body, LocalId l) {
    return l.valid() && l.index() > 0 && l.index() < body.locals.len() &&
           !body.locals[l].is_user;
}

// 无投影的 Place 才能做局部值替换（投影语义需独立建模）。
inline bool plain(Place p) { return p.valid() && !p.has_projections(); }
inline bool samePlace(Place a, Place b) {
    return a.local == b.local && a.proj_off == b.proj_off && a.proj_len == b.proj_len;
}

void rewritePlace(Place& p, const std::unordered_map<uint32_t, Place>& subst) {
    if (!plain(p)) return;
    auto it = subst.find(p.local.index());
    if (it != subst.end()) p = it->second;
}

void rewriteStmtUses(Statement& s, Body& body,
                     const std::unordered_map<uint32_t, Place>& subst) {
    if (s.op != Op::Assign) return;
    Rvalue& rv = s.rvalue;
    switch (rv.op) {
        case Op::Copy:
        case Op::Move:
        case Op::Un:
        case Op::Cast:
        case Op::Load:
        case Op::Guard:
            rewritePlace(rv.a, subst);
            break;
        case Op::Bin:
        case Op::Store:
            rewritePlace(rv.a, subst);
            rewritePlace(rv.b, subst);
            break;
        case Op::Aggregate:
            for (uint32_t i = 0; i < rv.operands.n; ++i) {
                const uint32_t idx = rv.operands.off + i;
                if (idx < body.operand_pool.size()) rewritePlace(body.operand_pool[idx], subst);
            }
            break;
        default: break;
    }
}

void rewriteTermUses(Terminator& t, Body& body,
                     const std::unordered_map<uint32_t, Place>& subst) {
    switch (t.op) {
        case Op::SwitchInt:
        case Op::DropTerm:
        case Op::Throw:
            rewritePlace(t.place, subst);
            break;
        case Op::Call:
            for (uint32_t i = 0; i < t.operands.n; ++i) {
                const uint32_t idx = t.operands.off + i;
                if (idx < body.operand_pool.size()) rewritePlace(body.operand_pool[idx], subst);
            }
            break;
        default: break;
    }
}

void invalidateDef(std::unordered_map<uint32_t, Place>& subst, LocalId def) {
    if (!def.valid()) return;
    subst.erase(def.index());
    for (auto it = subst.begin(); it != subst.end();) {
        if (it->second.local == def) it = subst.erase(it);
        else ++it;
    }
}

}  // namespace

void pass_simplify(PassContext& /*ctx*/, Body& body) {
    requirePre("simplify", body);
    const uint32_t nblk = body.blocks.len();
    for (uint32_t bi = 0; bi < nblk; ++bi) {
        BlockData& blk = body.blocks[BlockId(bi)];
        std::vector<Statement> kept;
        kept.reserve(blk.statements.size());
        for (Statement& s : blk.statements) {
            if (s.op == Op::Nop) continue;
            if (s.op == Op::Assign && s.rvalue.op == Op::Copy && plain(s.place) &&
                s.place.local == s.rvalue.a.local && !s.place.has_projections() &&
                !s.rvalue.a.has_projections())
                continue;  // x = x 无效果
            kept.push_back(std::move(s));
        }
        blk.statements = std::move(kept);
    }
    // Goto 空跳板消除（不进入 START）
    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t bi = 0; bi < nblk; ++bi) {
            Terminator& t = body.blocks[BlockId(bi)].terminator;
            if (t.op != Op::Goto || !t.target.valid() || t.target.index() == 0 ||
                t.target.index() >= nblk)
                continue;
            const BlockData& tb = body.blocks[t.target];
            if (!tb.statements.empty() || tb.terminator.op != Op::Goto) continue;
            const BlockId next = tb.terminator.target;
            if (next == t.target) continue;
            t.target = next;
            changed = true;
        }
    }
    CfgEditor(body).rebuild_preds();
}

void pass_copyprop(PassContext& /*ctx*/, Body& body) {
    requirePre("copyprop", body);
    const uint32_t nblk = body.blocks.len();
    for (uint32_t bi = 0; bi < nblk; ++bi) {
        BlockData& blk = body.blocks[BlockId(bi)];
        std::unordered_map<uint32_t, Place> subst;
        for (Statement& s : blk.statements) {
            rewriteStmtUses(s, body, subst);
            // 收集本语句定义的局部量
            std::vector<LocalId> defs;
            ops_for_each_def(s, body, [&](Place p) {
                if (plain(p)) defs.push_back(p.local);
            });
            for (LocalId d : defs) invalidateDef(subst, d);
            if (s.op == Op::Assign && s.rvalue.op == Op::Copy && plain(s.place) &&
                plain(s.rvalue.a) && isTemp(body, s.place.local) &&
                s.rvalue.a.local != s.place.local) {
                subst[s.place.local.index()] = s.rvalue.a;
            }
        }
        rewriteTermUses(blk.terminator, body, subst);
    }
}

void pass_cse(PassContext& /*ctx*/, Body& body) {
    requirePre("cse", body);
    struct Key {
        Op op;
        int32_t subop;
        Place a, b;
        Ty result_ty;
        LocalId dst;
    };
    const uint32_t nblk = body.blocks.len();
    for (uint32_t bi = 0; bi < nblk; ++bi) {
        BlockData& blk = body.blocks[BlockId(bi)];
        std::vector<Key> avail;
        for (Statement& s : blk.statements) {
            std::vector<LocalId> defs;
            ops_for_each_def(s, body, [&](Place p) {
                if (plain(p)) defs.push_back(p.local);
            });
            if (s.op == Op::Assign && isTemp(body, s.place.local) && plain(s.place)) {
                const Rvalue& rv = s.rvalue;
                const bool pure = rv.op == Op::Bin || rv.op == Op::Un || rv.op == Op::Cast;
                const bool may_trap = rv.op == Op::Bin &&
                    (rv.bin_op == MB_DIV || rv.bin_op == MB_MOD ||
                     rv.bin_op == MB_IDIV || rv.bin_op == MB_IMOD);
                if (pure && !may_trap && plain(rv.a) && (rv.op != Op::Bin || plain(rv.b))) {
                    const int32_t sub = (rv.op == Op::Bin) ? rv.bin_op
                                      : (rv.op == Op::Un) ? rv.un_op : 0;
                    for (const Key& k : avail) {
                        if (k.op == rv.op && k.subop == sub && k.result_ty == rv.result_ty &&
                            samePlace(k.a, rv.a) && (rv.op != Op::Bin || samePlace(k.b, rv.b))) {
                            Statement rep;
                            rep.op = Op::Assign;
                            rep.place = s.place;
                            rep.rvalue.op = Op::Copy;
                            rep.rvalue.a = Place::of(k.dst);
                            rep.rvalue.result_ty = rv.result_ty;
                            rep.span = s.span;
                            s = std::move(rep);
                            break;
                        }
                    }
                }
            }
            // 任何定义使引用该局部量的候选失效
            auto defined = [&](Place p) {
                for (LocalId d : defs)
                    if (p.local == d) return true;
                return false;
            };
            std::vector<Key> next;
            next.reserve(avail.size() + 1);
            for (const Key& k : avail) {
                if (defined(k.a) || defined(k.b) || defined(Place::of(k.dst))) continue;
                next.push_back(k);
            }
            if (s.op == Op::Assign && s.rvalue.op != Op::Copy && plain(s.place) &&
                isTemp(body, s.place.local) &&
                (s.rvalue.op == Op::Bin || s.rvalue.op == Op::Un || s.rvalue.op == Op::Cast) &&
                plain(s.rvalue.a) &&
                (s.rvalue.op != Op::Bin || plain(s.rvalue.b))) {
                next.push_back(Key{s.rvalue.op,
                                   (s.rvalue.op == Op::Bin) ? s.rvalue.bin_op
                                   : (s.rvalue.op == Op::Un) ? s.rvalue.un_op : 0,
                                   s.rvalue.a, s.rvalue.b, s.rvalue.result_ty,
                                   s.place.local});
            }
            avail = std::move(next);
        }
    }
}

void pass_deadcode(PassContext& /*ctx*/, Body& body) {
    requirePre("deadcode", body);
    const uint32_t nblk = body.blocks.len();
    const uint32_t nloc = body.locals.len();

    auto bits = [nloc]() { return std::vector<uint8_t>(nloc, 0); };
    std::vector<std::vector<uint8_t>> use(nblk, bits()), def(nblk, bits());
    auto mark = [](std::vector<uint8_t>& bs, Place p) {
        if (p.valid() && p.local.index() < bs.size()) bs[p.local.index()] = 1;
    };
    for (uint32_t bi = 0; bi < nblk; ++bi) {
        const BlockData& blk = body.blocks[BlockId(bi)];
        for (const Statement& s : blk.statements) {
            ops_for_each_use(s, body, [&](Place p) { mark(use[bi], p); });
            ops_for_each_escape(s, body, [&](Place p) { mark(use[bi], p); });
            ops_for_each_def(s, body, [&](Place p) { mark(def[bi], p); });
        }
        const Terminator& t = blk.terminator;
        ops_for_each_use(t, body, [&](Place p) { mark(use[bi], p); });
        ops_for_each_escape(t, body, [&](Place p) { mark(use[bi], p); });
        ops_for_each_def(t, body, [&](Place p) { mark(def[bi], p); });
    }
    std::vector<std::vector<uint8_t>> liveIn(nblk, bits()), liveOut(nblk, bits());
    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t bi = nblk; bi-- > 0;) {
            std::vector<uint8_t> out = bits();
            ops_for_each_successor(body.blocks[BlockId(bi)].terminator, body,
                                   [&](BlockId succ, EdgeKind) {
                                       if (succ.valid() && succ.index() < nblk)
                                           for (uint32_t l = 0; l < nloc; ++l)
                                               if (liveIn[succ.index()][l]) out[l] = 1;
                                   });
            std::vector<uint8_t> in = use[bi];
            for (uint32_t l = 0; l < nloc; ++l)
                if (out[l] && !def[bi][l]) in[l] = 1;
            for (uint32_t l = 0; l < nloc; ++l) {
                if (out[l] != liveOut[bi][l]) { liveOut[bi] = out; changed = true; break; }
            }
            for (uint32_t l = 0; l < nloc; ++l) {
                if (in[l] != liveIn[bi][l]) { liveIn[bi] = in; changed = true; break; }
            }
        }
    }

    for (uint32_t bi = 0; bi < nblk; ++bi) {
        BlockData& blk = body.blocks[BlockId(bi)];
        // 从块末 liveOut 出发，先处理终结符的 use/def，再逆序处理语句
        std::vector<uint8_t> live = liveOut[bi];
        ops_for_each_use(blk.terminator, body, [&](Place p) { mark(live, p); });
        ops_for_each_escape(blk.terminator, body, [&](Place p) { mark(live, p); });
        ops_for_each_def(blk.terminator, body, [&](Place p) {
            if (plain(p)) live[p.local.index()] = 0;
        });
        std::vector<Statement> kept;
        kept.reserve(blk.statements.size());
        for (uint32_t si = blk.statements.size(); si-- > 0;) {
            Statement& s = blk.statements[si];
            bool dead = false;
            if (s.op == Op::Assign && plain(s.place) && isTemp(body, s.place.local) &&
                !live[s.place.local.index()]) {
                // 纯右值可删；Aggregate/Load/Guard 视为纯（PreOwnership 阶段无 RC 效果）
                dead = true;
            }
            if (dead) continue;
            std::vector<LocalId> defs;
            ops_for_each_def(s, body, [&](Place p) {
                if (plain(p)) defs.push_back(p.local);
            });
            ops_for_each_use(s, body, [&](Place p) { mark(live, p); });
            ops_for_each_escape(s, body, [&](Place p) { mark(live, p); });
            for (LocalId d : defs) if (d.index() < nloc) live[d.index()] = 0;
            kept.push_back(std::move(s));
        }
        std::reverse(kept.begin(), kept.end());
        blk.statements = std::move(kept);
    }
}

void register_opt_passes(PassManager& pm) {
    auto add = [&](const char* name, PassFn fn) {
        PassInfo p;
        p.name = name;
        p.policy = PassPolicy::OptionalDefaultOn;
        p.after = {"ty_lattice"};
        p.run = fn;
        pm.add(p);
    };
    add("simplify", pass_simplify);
    add("copyprop", pass_copyprop);
    add("cse", pass_cse);
    add("deadcode", pass_deadcode);
}

}  // namespace qotc
