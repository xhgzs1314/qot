// specialize（受控单态化 + ty_lattice 驱动去装箱 / guard / 循环版本化，设计 §6.1/§6.2）。
//   * 唯一类型守卫为 ops.def 的 Guard，AOT 与直译器同源执行；
//   * 运行时 tag 约束求解给出"每个 Any 槽在所有定义点均为单一 tag"的证据，
//     据此去装箱成 I64/F64/Bool 标量槽，原生 QBE 运算成为唯一快路径；
//   * 受控单态化：仅对实参 tag 单一的热函数生成带入口守卫的克隆，超限回退动态 ABI；
//   * 循环版本化：热循环所在函数经入口守卫分裂出标量快路径实例，
//     守卫失败时整函数回退动态路径（含原循环），语义与动态路径逐位一致。
#include "qot/pass_specialize.h"

#include "qot/mir_module.h"
#include "qot/mir_ops.h"
#include "qot/mir_rt.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace qotc {
namespace {

enum class RTag : uint8_t { Bottom = 0, Int, Num, Bool, Unknown };

int tagValue(RTag t) {
    switch (t) {
        case RTag::Int: return QMIR_VT_INT;
        case RTag::Num: return QMIR_VT_NUM;
        case RTag::Bool: return QMIR_VT_BOOL;
        default: return -1;
    }
}

Ty scalarTy(RTag t, const TyInterner& tys) {
    switch (t) {
        case RTag::Int: return tys.i64();
        case RTag::Num: return tys.f64();
        case RTag::Bool: return tys.bool_();
        default: return nullptr;
    }
}

int castFromAny(RTag t) {
    switch (t) {
        case RTag::Int: return MC_ANY_TO_I64;
        case RTag::Num: return MC_ANY_TO_F64;
        case RTag::Bool: return MC_ANY_TO_BOOL;
        default: return MC_NONE;
    }
}

int castToAny(RTag t) {
    switch (t) {
        case RTag::Int: return MC_I64_TO_ANY;
        case RTag::Num: return MC_F64_TO_ANY;
        case RTag::Bool: return MC_BOOL_TO_ANY;
        default: return MC_NONE;
    }
}

bool isAnyTy(Ty t) { return t && (t->kind == TyKind::Any || t->kind == TyKind::Top); }
bool isCompare(int op) { return op >= MB_GT && op <= MB_NE; }
bool exactNumArith(int op) {
    return op == MB_ADD || op == MB_SUB || op == MB_MUL || op == MB_POW;
}

// 与 qotrt_arith 逐位等价的可去装箱 Bin：
//   * VT_NUM ⊕ VT_NUM 走 double 路径（排除 DIV 因除零 IEEE vs SIGFPE、MOD 因 fmod 差异）；
//   * VT_INT / VT_NUM 比较走精确 i64 / double，结果均 VT_BOOL。
bool exactScalarBin(RTag a, RTag b, int op, RTag* out) {
    if (a != b || a == RTag::Bottom || a == RTag::Unknown) return false;
    if (isCompare(op)) { *out = RTag::Bool; return true; }
    if (a == RTag::Num && exactNumArith(op)) { *out = RTag::Num; return true; }
    return false;
}

RTag constTag(const Body& body, ConstId cid) {
    if (!cid.valid() || cid.index() >= body.consts.len()) return RTag::Unknown;
    switch (body.consts[cid].kind) {
        case ConstKind::Int: return RTag::Int;
        case ConstKind::Float: return RTag::Num;
        case ConstKind::Bool: return RTag::Bool;
        default: return RTag::Unknown;
    }
}

RTag anyCastTag(int ck) {
    switch (ck) {
        case MC_I64_TO_ANY:
        case MC_I32_TO_ANY:
        case MC_U64_TO_ANY:
        case MC_U32_TO_ANY: return RTag::Int;
        case MC_F64_TO_ANY:
        case MC_F32_TO_ANY: return RTag::Num;
        case MC_BOOL_TO_ANY: return RTag::Bool;
        default: return RTag::Unknown;
    }
}

RTag castAnyTarget(int ck) {
    switch (ck) {
        case MC_ANY_TO_I64:
        case MC_ANY_TO_I32:
        case MC_ANY_TO_U64: return RTag::Int;
        case MC_ANY_TO_F64:
        case MC_ANY_TO_F32: return RTag::Num;
        case MC_ANY_TO_BOOL: return RTag::Bool;
        default: return RTag::Unknown;
    }
}

// 单调 must 约束求解：初始 Bottom，逐定义点求交；结果 T 表示运行时 V16 tag 必为 T。
// assumptions 用于单态化克隆的形参守卫前置条件。
std::vector<RTag> solveTags(const Body& body,
                            const std::unordered_map<uint32_t, RTag>& assumptions = {}) {
    const uint32_t n = body.locals.len();
    std::vector<RTag> tags(n, RTag::Bottom);
    for (const auto& kv : assumptions) {
        if (kv.first < n && isAnyTy(body.locals[LocalId(kv.first)].ty)) tags[kv.first] = kv.second;
    }
    auto get = [&](Place p) -> RTag {
        if (!p.valid() || p.has_projections() || p.local.index() >= n) return RTag::Unknown;
        Ty lt = body.locals[p.local].ty;
        if (!isAnyTy(lt)) {
            if (lt && (lt->kind == TyKind::I64 || lt->kind == TyKind::U64 ||
                       lt->kind == TyKind::I32 || lt->kind == TyKind::U32)) return RTag::Int;
            if (lt && (lt->kind == TyKind::F64 || lt->kind == TyKind::F32)) return RTag::Num;
            if (lt && lt->kind == TyKind::Bool) return RTag::Bool;
            return RTag::Bottom;
        }
        return tags[p.local.index()];
    };
    auto meet = [](RTag a, RTag b) -> RTag {
        if (a == RTag::Bottom) return b;
        if (b == RTag::Bottom) return a;
        return a == b ? a : RTag::Unknown;
    };
    for (int iter = 0; iter < 16; ++iter) {
        bool changed = false;
        for (uint32_t bi = 0; bi < body.blocks.len(); ++bi) {
            for (const Statement& s : body.blocks[BlockId(bi)].statements) {
                if (s.op != Op::Assign || !s.place.valid() || s.place.has_projections() ||
                    s.place.local.index() >= n)
                    continue;
                const uint32_t di = s.place.local.index();
                if (!isAnyTy(body.locals[LocalId(di)].ty)) continue;
                const Rvalue& rv = s.rvalue;
                RTag t = RTag::Unknown;
                switch (rv.op) {
                    case Op::Copy:
                    case Op::Move: t = get(rv.a); break;
                    case Op::Const: t = constTag(body, rv.constant); break;
                    case Op::Bin: {
                        RTag out = RTag::Bottom;
                        if (exactScalarBin(get(rv.a), get(rv.b), rv.bin_op, &out)) t = out;
                        break;
                    }
                    case Op::Un:
                        if (get(rv.a) == RTag::Num && rv.un_op == MU_NEG) t = RTag::Num;
                        else if (get(rv.a) == RTag::Int && rv.un_op == MU_BITNOT) t = RTag::Int;
                        break;
                    case Op::Cast:
                        t = anyCastTag(rv.un_op);
                        break;
                    default: break;
                }
                RTag want = meet(tags[di], t);
                if (want != tags[di]) { tags[di] = want; changed = true; }
            }
        }
        if (!changed) break;
    }
    return tags;
}

Statement makeCast(LocalId dst, LocalId src, int kind, Ty resultTy) {
    Statement st;
    st.op = Op::Assign;
    st.place = Place::of(dst);
    st.rvalue.op = Op::Cast;
    st.rvalue.un_op = kind;
    st.rvalue.a = Place::of(src);
    st.rvalue.result_ty = resultTy;
    return st;
}

// 校验候选集合：每个候选 local 的所有定义都必须能无损转为标量域，
// 否则从集合中剔除（保证 applyUnbox 永不产生需要运行时守卫的强制转换）。
void validateUnboxSet(const Body& body, const TyInterner& tys,
                      const std::vector<RTag>& tags, std::unordered_set<uint32_t>& only) {
    const uint32_t n = body.locals.len();
    auto isSpecial = [&](Place p) -> bool {
        return p.valid() && !p.has_projections() && p.local.index() < n &&
               only.count(p.local.index()) != 0;
    };
    auto stag = [&](Place p) -> RTag {
        if (!p.valid() || p.has_projections() || p.local.index() >= n) return RTag::Unknown;
        if (only.count(p.local.index())) return tags[p.local.index()];
        Ty lt = body.locals[p.local].ty;
        if (lt && (lt->kind == TyKind::I64 || lt->kind == TyKind::U64 ||
                   lt->kind == TyKind::I32 || lt->kind == TyKind::U32)) return RTag::Int;
        if (lt && (lt->kind == TyKind::F64 || lt->kind == TyKind::F32)) return RTag::Num;
        if (lt && lt->kind == TyKind::Bool) return RTag::Bool;
        return RTag::Bottom;  // 未去装箱的 Any 槽
    };
    for (int iter = 0; iter < 8; ++iter) {
        bool changed = false;
        for (uint32_t li = 1; li < n; ++li) {
            if (!only.count(li)) continue;
            const RTag dt = tags[li];
            bool ok = true;
            for (uint32_t bi = 0; bi < body.blocks.len() && ok; ++bi) {
                const BlockData& blk = body.blocks[BlockId(bi)];
                for (const Statement& s : blk.statements) {
                    if (s.op != Op::Assign || !s.place.valid() || s.place.has_projections() ||
                        s.place.local.index() != li)
                        continue;
                    const Rvalue& rv = s.rvalue;
                    RTag at = stag(rv.a), bt = stag(rv.b);
                    switch (rv.op) {
                        case Op::Const:
                            ok = constTag(body, rv.constant) == dt;
                            break;
                        case Op::Copy:
                        case Op::Move:
                            ok = at == dt;
                            break;
                        case Op::Bin: {
                            RTag res = RTag::Bottom;
                            ok = exactScalarBin(at, bt, rv.bin_op, &res) && res == dt;
                            break;
                        }
                        case Op::Un:
                            ok = (dt == RTag::Num && at == RTag::Num && rv.un_op == MU_NEG) ||
                                 (dt == RTag::Int && at == RTag::Int && rv.un_op == MU_BITNOT);
                            break;
                        case Op::Cast: {
                            const int ck = rv.un_op;
                            if (ck >= MC_I64_TO_ANY && ck <= MC_BOOL_TO_ANY) {
                                // 仅同宽标量装箱可折叠为标量 Copy（I32/U32/F32 需显式扩宽，排除）
                                const bool sameWidth = ck == MC_I64_TO_ANY ||
                                                       ck == MC_U64_TO_ANY ||
                                                       ck == MC_F64_TO_ANY ||
                                                       ck == MC_BOOL_TO_ANY;
                                ok = sameWidth && anyCastTag(ck) == dt && at == dt;
                            }
                            else if (ck >= MC_ANY_TO_I64 && ck <= MC_ANY_TO_BOOL)
                                ok = castAnyTarget(ck) == dt && at == RTag::Bottom;  // Any 解包为标量
                            else ok = false;
                            break;
                        }
                        default:
                            ok = false;
                            break;
                    }
                }
                const Terminator& t = blk.terminator;
                if (t.op == Op::Call && t.place.valid() && t.place.local.index() == li)
                    ok = false;  // Call 结果 tag 不可静态证明
            }
            if (!ok) { only.erase(li); changed = true; }
        }
        if (!changed) break;
    }
    (void)tys;
}

// 把 provable 的 Any local 的 decl.ty 改为标量，并补齐所有跨语句的 box/unbox Cast。
// 每次跨界都分配全新临时槽（线性所有权：每个 Owned Any 临时只被消费一次）。
uint32_t applyUnbox(Body& body, const TyInterner& tys, const std::vector<RTag>& tags,
                    const std::unordered_set<uint32_t>* restrictTo = nullptr) {
    std::unordered_set<uint32_t> only;
    if (restrictTo) {
        // restrictTo 中可含已是标量的克隆形参 spVal（需参与跨界装箱/解包）
        for (uint32_t li : *restrictTo)
            if (li > 0 && li < body.locals.len() &&
                tags[li] != RTag::Bottom && tags[li] != RTag::Unknown)
                only.insert(li);
    } else {
        for (uint32_t li = 1; li < body.locals.len(); ++li) {
            RTag t = tags[li];
            if (t == RTag::Bottom || t == RTag::Unknown) continue;
            if (!isAnyTy(body.locals[LocalId(li)].ty)) continue;
            only.insert(li);
        }
    }
    validateUnboxSet(body, tys, tags, only);
    const uint32_t origLocals = body.locals.len();
    auto isSpecial = [&](Place p) -> bool {
        return p.valid() && !p.has_projections() && p.local.index() < origLocals &&
               only.count(p.local.index()) != 0;
    };
    // 仅对真正改动的 local（only 集合）标记为标量；其余保持原状不触碰。
    auto stag = [&](Place p) -> RTag {
        return isSpecial(p) ? tags[p.local.index()] : RTag::Bottom;
    };
    auto freshAny = [&]() -> LocalId {
        LocalDecl d; d.ty = tys.any();
        return body.locals.push(d);
    };
    auto freshScalar = [&](RTag t) -> LocalId {
        LocalDecl d; d.ty = scalarTy(t, tys);
        return body.locals.push(d);
    };
    auto declScalarTag = [](Ty t) -> RTag {
        if (!t) return RTag::Bottom;
        switch (t->kind) {
            case TyKind::I32: case TyKind::U32:
            case TyKind::I64: case TyKind::U64: return RTag::Int;
            case TyKind::F32: case TyKind::F64: return RTag::Num;
            case TyKind::Bool: return RTag::Bool;
            default: return RTag::Bottom;
        }
    };
    // 去装箱后的标量槽（含 specialize 追加的 spVal 临时）-> 全新 Any 槽（消费一次）
    auto ensureAny = [&](Place& p, std::vector<Statement>* pre) -> void {
        if (!p.valid() || p.has_projections() || p.local.index() >= body.locals.len()) return;
        RTag t = RTag::Bottom;
        if (isSpecial(p)) t = tags[p.local.index()];
        else if (p.local.index() >= origLocals)
            t = declScalarTag(body.locals[p.local].ty);  // 克隆形参 spVal 等新标量槽
        if (t == RTag::Bottom) return;  // 原本即 Any 槽
        LocalId tmp = freshAny();
        pre->push_back(makeCast(tmp, p.local, castToAny(t), tys.any()));
        p = Place::of(tmp);
    };
    // 未去装箱的 Any 槽 -> 全新标量槽（消费一次）；原标量槽无需转换
    auto ensureScalar = [&](Place& p, RTag want, std::vector<Statement>* pre) -> void {
        if (!p.valid() || p.has_projections() || p.local.index() >= origLocals) return;
        if (!isAnyTy(body.locals[p.local].ty) || isSpecial(p)) return;
        LocalId tmp = freshScalar(want);
        pre->push_back(makeCast(tmp, p.local, castFromAny(want), scalarTy(want, tys)));
        p = Place::of(tmp);
    };

    for (uint32_t li : only) body.locals[LocalId(li)].ty = scalarTy(tags[li], tys);

    for (uint32_t bi = 0; bi < body.blocks.len(); ++bi) {
        BlockData& blk = body.blocks[BlockId(bi)];
        std::vector<Statement> out;
        out.reserve(blk.statements.size() + 4);
        for (Statement s : blk.statements) {
            if (s.op != Op::Assign) {
                if (s.op == Op::Retain || s.op == Op::Release || s.op == Op::Trace ||
                    s.op == Op::Drop) {
                    if (isSpecial(s.place)) continue;  // 标量槽无 RC/Drop
                }
                out.push_back(std::move(s));
                continue;
            }
            std::vector<Statement> pre;
            const RTag dt = stag(s.place);
            Rvalue& rv = s.rvalue;
            const bool affected = dt != RTag::Bottom || isSpecial(rv.a) ||
                                  isSpecial(rv.b) || rv.op == Op::Guard;
            if (!affected) { out.push_back(std::move(s)); continue; }
            switch (rv.op) {
                case Op::Copy:
                case Op::Move:
                    if (dt != RTag::Bottom) {
                        ensureScalar(rv.a, dt, &pre);
                        rv.result_ty = scalarTy(dt, tys);
                    } else {
                        ensureAny(rv.a, &pre);
                        rv.result_ty = tys.any();
                    }
                    break;
                case Op::Const:
                    rv.result_ty = dt != RTag::Bottom ? scalarTy(dt, tys) : tys.any();
                    break;
                case Op::Bin: {
                    const RTag at = stag(rv.a), bt = stag(rv.b);
                    RTag res = RTag::Bottom;
                    if (dt != RTag::Bottom && exactScalarBin(at, bt, rv.bin_op, &res) &&
                        res == dt) {
                        rv.result_ty = scalarTy(dt, tys);
                    } else {
                        ensureAny(rv.a, &pre);
                        ensureAny(rv.b, &pre);
                        rv.result_ty = tys.any();
                    }
                    break;
                }
                case Op::Un: {
                    const RTag at = stag(rv.a);
                    const bool typed = dt != RTag::Bottom && at == dt &&
                                       ((dt == RTag::Num && rv.un_op == MU_NEG) ||
                                        (dt == RTag::Int && rv.un_op == MU_BITNOT));
                    if (typed) {
                        rv.result_ty = scalarTy(dt, tys);
                    } else {
                        ensureAny(rv.a, &pre);
                        rv.result_ty = tys.any();
                    }
                    break;
                }
                case Op::Cast: {
                    const int ck = rv.un_op;
                    if (ck >= MC_I64_TO_ANY && ck <= MC_BOOL_TO_ANY) {
                        if (dt != RTag::Bottom) {
                            ensureScalar(rv.a, dt, &pre);
                            rv.op = Op::Copy;
                            rv.un_op = MC_NONE;
                            rv.result_ty = scalarTy(dt, tys);
                        } else {
                            ensureScalar(rv.a, anyCastTag(ck), &pre);
                            rv.result_ty = tys.any();
                        }
                    } else if (ck >= MC_ANY_TO_I64 && ck <= MC_ANY_TO_BOOL) {
                        ensureAny(rv.a, &pre);
                        rv.result_ty = dt != RTag::Bottom ? scalarTy(dt, tys)
                                                          : scalarTy(castAnyTarget(ck), tys);
                    }
                    break;
                }
                case Op::Guard:
                    ensureAny(rv.a, &pre);
                    rv.result_ty = tys.bool_();
                    break;
                case Op::Thrown:
                    rv.result_ty = tys.any();
                    break;
                default: break;
            }
            for (auto& p : pre) out.push_back(std::move(p));
            out.push_back(std::move(s));
        }
        blk.statements = std::move(out);
        Terminator& t = blk.terminator;
        std::vector<Statement> pre;
        if (t.op == Op::SwitchInt) {
            if (stag(t.place) == RTag::Bottom) ensureAny(t.place, &pre);
        } else if (t.op == Op::Call) {
            for (uint32_t k = 0; k < t.operands.n; ++k) {
                uint32_t idx = t.operands.off + k;
                if (idx >= body.operand_pool.size()) break;
                ensureAny(body.operand_pool[idx], &pre);
            }
        } else if (t.op == Op::Return || t.op == Op::Throw || t.op == Op::DropTerm) {
            ensureAny(t.place, &pre);
        }
        if (!pre.empty()) {
            blk.statements.insert(blk.statements.end(),
                                  std::make_move_iterator(pre.begin()),
                                  std::make_move_iterator(pre.end()));
        }
    }
    return body.locals.len() - origLocals;
}

// 把函数体 F 克隆出一个入口带 Guard 的受控单态化实例（params 子集假设为 tag）。
// 形参 local 保持原 Any（供 Guard/deopt 使用），快路径用新建标量局部 spVal 承接去装箱值。
FuncId makeSpecializedClone(MirModule& mod, FuncId src, RTag tag,
                            const std::vector<uint32_t>& specParams) {
    const FuncDecl& sf = mod.func(src);
    const TyInterner& tys = mod.types();
    Body b = sf.body;
    const uint32_t nblk = b.blocks.len();
    std::vector<BlockData> oldBlocks;
    oldBlocks.reserve(nblk);
    for (uint32_t i = 0; i < nblk; ++i) oldBlocks.push_back(std::move(b.blocks[BlockId(i)]));
    b.blocks.clear();
    b.blocks.push(BlockData{});  // 新 bb0：守卫入口（verify 禁止跳入 bb0）
    b.blocks.push(BlockData{});  // 新 bb1：去装箱前驱（绝不与原入口/循环头共用）
    for (auto& blk : oldBlocks) b.blocks.push(std::move(blk));
    const BlockId preheader = BlockId(1);
    const BlockId fast = BlockId(2);

    // 每个被专门化的形参对应一个新标量局部 spVal 与一个 Bool 守卫结果 gbool
    std::vector<LocalId> spVal(specParams.size()), gbool(specParams.size());
    std::unordered_map<uint32_t, LocalId> paramToScalar;
    for (size_t k = 0; k < specParams.size(); ++k) {
        LocalDecl sd; sd.ty = scalarTy(tag, tys);
        spVal[k] = b.locals.push(sd);
        LocalDecl gd; gd.ty = tys.bool_();
        gbool[k] = b.locals.push(gd);
        paramToScalar[1 + specParams[k]] = spVal[k];
    }
    auto remap = [&](Place& p) {
        if (!p.valid() || p.has_projections()) return;
        auto it = paramToScalar.find(p.local.index());
        if (it != paramToScalar.end()) p.local = it->second;
    };
    // 原函数体（现位于 bb2..）内所有被专门化形参引用改为 spVal，块号统一 +2
    auto shiftBlock = [&](BlockId& id) {
        if (id.valid()) id = BlockId(id.value + 2);
    };
    const uint32_t origCases = static_cast<uint32_t>(b.switch_cases.size());
    for (uint32_t k = 0; k < origCases; ++k) shiftBlock(b.switch_cases[k].target);
    for (uint32_t bi = 2; bi <= nblk + 1; ++bi) {
        BlockData& blk = b.blocks[BlockId(bi)];
        for (Statement& s : blk.statements) {
            remap(s.place);
            remap(s.rvalue.a);
            remap(s.rvalue.b);
        }
        remap(blk.terminator.place);
        shiftBlock(blk.terminator.target);
        shiftBlock(blk.terminator.unwind);
        shiftBlock(blk.terminator.otherwise);
    }
    for (Place& p : b.operand_pool) remap(p);

    const BlockId deopt = b.blocks.push(BlockData{});
    BlockData& entry = b.blocks[Body::entry()];
    entry.span = sf.body.blocks[Body::entry()].span;
    for (size_t k = 0; k < specParams.size(); ++k) {
        Statement g;
        g.op = Op::Assign;
        g.place = Place::of(gbool[k]);
        g.rvalue.op = Op::Guard;
        g.rvalue.a = Place::of(LocalId(1 + specParams[k]));
        g.rvalue.un_op = tagValue(tag);
        g.rvalue.result_ty = tys.bool_();
        entry.statements.push_back(std::move(g));
    }
    auto addSwitchOn = [&](BlockId blk, LocalId cond, BlockId onTrue, BlockId onFalse) {
        const ConstId ctrue = b.consts.push(ConstValue::make_bool(true));
        const uint32_t off = static_cast<uint32_t>(b.switch_cases.size());
        b.switch_cases.push_back(SwitchCase{ctrue, onTrue});
        Terminator t;
        t.op = Op::SwitchInt;
        t.place = Place::of(cond);
        t.cases_off = off;
        t.cases_n = 1;
        t.otherwise = onFalse;
        b.blocks[blk].terminator = t;
    };
    if (specParams.empty()) {
        Terminator g; g.op = Op::Goto; g.target = preheader;
        entry.terminator = g;
    } else {
        BlockId cur = Body::entry();
        for (size_t k = 0; k < specParams.size(); ++k) {
            BlockId next = (k + 1 < specParams.size()) ? b.blocks.push(BlockData{})
                                                       : preheader;
            addSwitchOn(cur, gbool[k], next, deopt);
            cur = next;
        }
    }
    {
        Terminator g; g.op = Op::Goto; g.target = fast;
        b.blocks[preheader].terminator = g;
    }

    // deopt 块：以原始 Any 形参调用原函数并返回
    {
        std::vector<Place> args;
        args.reserve(sf.sig.params.size());
        for (uint32_t i = 0; i < sf.sig.params.size(); ++i)
            args.push_back(Place::of(LocalId(1 + i)));
        LocalDecl rd; rd.ty = tys.any();
        LocalId retAny = b.locals.push(rd);
        Terminator t;
        t.op = Op::Call;
        t.callee = src;
        t.place = Place::of(retAny);
        t.operands = CfgEditor(b).add_operands(args);
        t.target = b.blocks.push(BlockData{});
        b.blocks[deopt].terminator = t;
        Terminator r; r.op = Op::Return; r.place = Place::of(retAny);
        b.blocks[t.target].terminator = r;
    }

    // 快路径入口：Any 形参 -> spVal 去装箱
    std::vector<Statement> unboxStmts;
    for (size_t k = 0; k < specParams.size(); ++k) {
        unboxStmts.push_back(makeCast(spVal[k], LocalId(1 + specParams[k]),
                                      castFromAny(tag), scalarTy(tag, tys)));
    }
    BlockData& pblk = b.blocks[preheader];
    pblk.statements.insert(pblk.statements.begin(),
                           std::make_move_iterator(unboxStmts.begin()),
                           std::make_move_iterator(unboxStmts.end()));

    // 在此之上做安全去装箱：spVal 视为已标量化局部，参与 only 集合以便跨界时装箱/解包
    std::vector<RTag> tags = solveTags(b);
    std::unordered_set<uint32_t> only;
    for (LocalId sv : spVal) {
        tags[sv.index()] = tag;
        only.insert(sv.index());
    }
    for (uint32_t li = 1; li < sf.body.locals.len(); ++li) {
        RTag t = tags[li];
        if (t != RTag::Bottom && t != RTag::Unknown &&
            isAnyTy(b.locals[LocalId(li)].ty))
            only.insert(li);
    }
    applyUnbox(b, tys, tags, &only);

    rebuild_preds(b);
    const std::string name = sf.name + "$spec" + (tag == RTag::Int ? "_i64" : "_f64");
    const FuncId newId = mod.add_user(name, sf.sig);
    FuncDecl& dst = mod.func(newId);
    dst.user_params = sf.user_params;
    dst.param_required = sf.param_required;
    dst.param_rest_idx = sf.param_rest_idx;
    dst.is_specialized = true;
    dst.body = std::move(b);
    dst.body.func = newId;
    return newId;
}

}  // namespace

void pass_specialize(PassContext& ctx, Body& body) {
    (void)ctx.types;
    if (body.phase != MirPhase::PreOwnership) return;
    // 单态化实例已由 pass_specialize_module 完成去装箱，避免二次改写跨界 Cast
    if (ctx.module && body.func.valid() && body.func.index() < ctx.module->count() &&
        ctx.module->func(body.func).is_specialized)
        return;
    std::vector<RTag> tags = solveTags(body);
    std::unordered_set<uint32_t> only;
    for (uint32_t li = 1; li < body.locals.len(); ++li) {
        RTag t = tags[li];
        if (t != RTag::Bottom && t != RTag::Unknown && isAnyTy(body.locals[LocalId(li)].ty))
            only.insert(li);
    }
    if (only.empty()) return;
    applyUnbox(body, *ctx.types, tags, &only);
    rebuild_preds(body);
}

void pass_specialize_module(MirModule& mod, const TyInterner& tys,
                            SpecializeStats* stats) {
    constexpr uint32_t kMaxSpecFuncs = 16;
    constexpr uint32_t kMaxSpecCalls = 128;
    constexpr uint32_t kMaxCalleeNodes = 120;

    // 1) 收集每个用户函数的调用点实参 tag（flow-insensitive must 证据）
    struct CallSite { uint32_t caller; uint32_t block; FuncId callee; };
    std::vector<CallSite> sites;
    std::vector<std::vector<RTag>> argTags;
    std::vector<std::vector<RTag>> fnTags;
    const uint32_t baseFuncs = mod.count();
    fnTags.resize(baseFuncs);
    for (uint32_t fi = 0; fi < baseFuncs; ++fi) {
        const FuncDecl& fd = mod.func(FuncId(fi));
        if (fd.is_builtin || fd.is_extern || fd.body.blocks.len() == 0) continue;
        fnTags[fi] = solveTags(fd.body);
    }
    for (uint32_t fi = 0; fi < baseFuncs; ++fi) {
        const Body& body = mod.func(FuncId(fi)).body;
        for (uint32_t bi = 0; bi < body.blocks.len(); ++bi) {
            const Terminator& t = body.blocks[BlockId(bi)].terminator;
            if (t.op != Op::Call || !t.callee.valid() || t.callee.index() >= baseFuncs)
                continue;
            const FuncDecl& callee = mod.func(t.callee);
            if (callee.is_builtin || callee.is_extern) continue;
            std::vector<RTag> at;
            bool ok = true;
            for (uint32_t k = 0; k < t.operands.n; ++k) {
                uint32_t idx = t.operands.off + k;
                if (idx >= body.operand_pool.size() ||
                    body.operand_pool[idx].has_projections() ||
                    body.operand_pool[idx].local.index() >= fnTags[fi].size()) {
                    ok = false; break;
                }
                at.push_back(fnTags[fi][body.operand_pool[idx].local.index()]);
            }
            if (ok) {
                sites.push_back(CallSite{fi, bi, t.callee});
                argTags.push_back(std::move(at));
            }
        }
    }

    // 2) 按 callee + 目标 tag 统计受益调用点，受控生成单态化实例
    struct SpecKey { uint32_t callee; uint8_t tag; };
    std::unordered_map<uint64_t, std::vector<uint32_t>> groups;
    auto keyOf = [](uint32_t callee, RTag t) -> uint64_t {
        return (uint64_t(callee) << 8) | static_cast<uint8_t>(t);
    };
    for (uint32_t si = 0; si < sites.size(); ++si) {
        const FuncDecl& callee = mod.func(sites[si].callee);
        if (callee.param_required >= 0 || callee.param_rest_idx >= 0) continue;  // 实参糖走包装
        for (uint32_t k = 0; k < callee.user_params && k < argTags[si].size(); ++k) {
            RTag t = argTags[si][k];
            if (t != RTag::Int && t != RTag::Num) continue;
            groups[keyOf(sites[si].callee.value, t)].push_back(si);
        }
    }
    std::vector<std::pair<SpecKey, FuncId>> created;
    uint32_t rewritten = 0;
    for (auto& kv : groups) {
        if (created.size() >= kMaxSpecFuncs || rewritten >= kMaxSpecCalls) break;
        const uint32_t calleeIdx = static_cast<uint32_t>(kv.first >> 8);
        const RTag tag = static_cast<RTag>(kv.first & 0xFF);
        const FuncDecl& callee = mod.func(FuncId(calleeIdx));
        if (callee.body.func != FuncId(calleeIdx)) continue;
        uint32_t nodes = 0;
        for (uint32_t bi = 0; bi < callee.body.blocks.len(); ++bi)
            nodes += static_cast<uint32_t>(callee.body.blocks[BlockId(bi)].statements.size()) + 1;
        if (nodes > kMaxCalleeNodes) continue;
        bool hasTry = false, hasUnwind = false;
        std::unordered_set<uint32_t> assigned;
        for (uint32_t bi = 0; bi < callee.body.blocks.len(); ++bi) {
            const BlockData& blk = callee.body.blocks[BlockId(bi)];
            if (blk.terminator.unwind.valid()) hasUnwind = true;
            if (blk.terminator.op == Op::Call && blk.terminator.place.valid())
                assigned.insert(blk.terminator.place.local.index());
            for (const Statement& s : blk.statements) {
                if (s.op == Op::TryEnter || s.op == Op::TryLeave) hasTry = true;
                if (s.op == Op::Assign && s.place.valid())
                    assigned.insert(s.place.local.index());
            }
        }
        if (hasTry || hasUnwind) continue;

        std::vector<uint32_t> specParams;
        std::vector<uint32_t> hitSites;
        for (uint32_t si : kv.second) {
            const CallSite& cs = sites[si];
            if (cs.callee.value != calleeIdx) continue;
            std::vector<uint32_t> ps;
            for (uint32_t k = 0; k < callee.user_params && k < argTags[si].size(); ++k)
                if (argTags[si][k] == tag) ps.push_back(k);
            if (ps.empty()) continue;
            // 同一实例只服务同一组参数假设（保守：取首个站点的参数集合）
            if (specParams.empty()) specParams = ps;
            else if (specParams != ps) continue;
            if (cs.caller == calleeIdx) continue;  // 避免自递归克隆回退环
            hitSites.push_back(si);
        }
        if (hitSites.empty()) continue;
        // 形参在函数中被重新赋值时不能假设其维持单一 tag（循环计数器等），放弃该组单态化
        bool paramMutated = false;
        for (uint32_t sp : specParams)
            if (assigned.count(1 + sp)) paramMutated = true;
        if (paramMutated) continue;
        const FuncId specId = makeSpecializedClone(mod, FuncId(calleeIdx), tag, specParams);
        created.emplace_back(SpecKey{calleeIdx, static_cast<uint8_t>(tag)}, specId);
        for (uint32_t si : hitSites) {
            const CallSite& cs = sites[si];
            Terminator& t = mod.func(FuncId(cs.caller)).body.blocks[BlockId(cs.block)].terminator;
            if (t.op == Op::Call && t.callee == FuncId(calleeIdx)) {
                t.callee = specId;
                ++rewritten;
            }
        }
    }
    if (stats) {
        stats->specialized_funcs = static_cast<uint32_t>(created.size());
        stats->rewritten_calls = rewritten;
    }
}

}  // namespace qotc
