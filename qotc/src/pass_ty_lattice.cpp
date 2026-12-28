#include "qot/pass_core.h"

#include <string>
#include <vector>

#include "qot/dataflow.h"
#include "qot/mir_ops.h"

namespace qotc {
namespace {

bool isAnyTy(Ty t) { return t && (t->kind == TyKind::Any || t->kind == TyKind::Top); }
bool isBottom(Ty t) { return t && t->kind == TyKind::Bottom; }
bool isScalarTy(Ty t) {
    if (!t) return false;
    switch (t->kind) {
        case TyKind::I32:
        case TyKind::U32:
        case TyKind::I64:
        case TyKind::U64:
        case TyKind::F32:
        case TyKind::F64:
        case TyKind::Bool:
        case TyKind::Ptr:
            return true;
        default:
            return false;
    }
}

struct TyState {
    std::vector<Ty> types;
    const TyInterner* tys = nullptr;

    bool join(const TyState& o) {
        if (types.size() < o.types.size()) types.resize(o.types.size(), nullptr);
        bool changed = false;
        for (size_t i = 0; i < o.types.size(); ++i) {
            if (!o.types[i]) continue;
            if (!types[i]) {
                types[i] = o.types[i];
                changed = true;
            } else if (tys && tys->join_into(types[i], o.types[i])) {
                changed = true;
            }
        }
        return changed;
    }
};

struct LatticeAnalysis {
    using Domain = TyState;
    const TyInterner* types;

    Domain bottom(const Body& body) const {
        Domain d;
        d.types.assign(body.locals.len(), types->bottom());
        d.tys = types;
        return d;
    }

    void init_start(const Body& body, Domain& d) const {
        d = bottom(body);
        for (uint32_t i = 0; i < body.locals.len(); ++i) {
            if (body.locals[LocalId(i)].is_arg) {
                d.types[i] = body.locals[LocalId(i)].ty;
            }
        }
    }

    [[noreturn]] static void fail(const std::string& msg) { throw MirError(msg); }

    bool compatible(Ty decl, Ty val) const {
        if (!val || isBottom(val)) return true;
        if (isAnyTy(decl)) return true;
        if (isAnyTy(val)) return false;
        Ty j = types->join(decl, val);
        return j == decl;
    }

    void checkAssign(const Body& body, const Statement& s, const Domain& st) const {
        const Place dst = s.place;
        if (!dst.valid() || dst.local.index() >= body.locals.len()) return;
        const Ty decl = body.locals[dst.local].ty;
        if (!decl || !types->owns(decl)) {
            fail("ty_lattice: 局部量 l" + std::to_string(dst.local.value) + " 类型不在 QOT-Ty 中");
        }
        if (dst.has_projections()) return;  // 投影类型细化留待后续单元
        const Rvalue& rv = s.rvalue;
        Ty rvTy = rv.result_ty;
        auto localTy = [&](Place p) -> Ty {
            if (!p.valid() || p.local.index() >= st.types.size()) return types->bottom();
            return st.types[p.local.index()];
        };
        auto operandTy = [&](Place p) -> Ty {
            Ty t = localTy(p);
            if (isBottom(t)) t = body.locals[p.local].ty;
            return t;
        };
        switch (rv.op) {
            case Op::Copy:
            case Op::Move: {
                Ty stTy = operandTy(rv.a);
                if (!rvTy) rvTy = stTy;
                if (isAnyTy(rvTy) != isAnyTy(decl)) {
                    fail("ty_lattice: l" + std::to_string(dst.local.value) +
                         " 赋值跨域（缺显式 Cast）");
                }
                if (rv.op == Op::Copy && isAnyTy(decl)) {
                    // 合法的动态复制
                }
                break;
            }
            case Op::Const:
                if (!rvTy) {
                    if (!rv.constant.valid() || rv.constant.index() >= body.consts.len())
                        fail("ty_lattice: 常量索引无效");
                    switch (body.consts[rv.constant].kind) {
                        case ConstKind::Int: rvTy = types->i64(); break;
                        case ConstKind::Float: rvTy = types->f64(); break;
                        case ConstKind::Bool: rvTy = types->bool_(); break;
                        case ConstKind::Str: rvTy = types->str(); break;
                        case ConstKind::None: rvTy = types->none(); break;
                    }
                    const_cast<Statement&>(s).rvalue.result_ty = rvTy;
                }
                break;
            case Op::Bin: {
                const Ty aT = operandTy(rv.a);
                const Ty bT = operandTy(rv.b);
                if (!rvTy) {
                    if (isAnyTy(aT) || isAnyTy(bT)) rvTy = types->any();
                    else if (rv.bin_op >= MB_GT && rv.bin_op <= MB_OR) rvTy = types->bool_();
                    else rvTy = aT;
                    const_cast<Statement&>(s).rvalue.result_ty = rvTy;
                }
                if (isAnyTy(rvTy)) {
                    if (!isAnyTy(aT) && !isBottom(aT))
                        fail("ty_lattice: 动态 Bin 操作数 l" + std::to_string(rv.a.local.value) +
                             " 未装箱");
                    if (!isAnyTy(bT) && !isBottom(bT))
                        fail("ty_lattice: 动态 Bin 操作数 l" + std::to_string(rv.b.local.value) +
                             " 未装箱");
                } else {
                    if (isAnyTy(aT) || isAnyTy(bT))
                        fail("ty_lattice: 标量 Bin 操作数含 Any（R5：缺显式转换）");
                }
                break;
            }
            case Op::Un: {
                const Ty aT = operandTy(rv.a);
                if (!rvTy) rvTy = isAnyTy(aT) ? types->any() : decl;
                if (isAnyTy(rvTy) != isAnyTy(aT)) {
                    if (!isBottom(aT))
                        fail("ty_lattice: Un 源与目标域不一致（l" +
                             std::to_string(rv.a.local.value) + "）");
                }
                const_cast<Statement&>(s).rvalue.result_ty = rvTy;
                break;
            }
            case Op::Cast: {
                const Ty aT = operandTy(rv.a);
                if (!rvTy) rvTy = decl;
                const int ck = rv.un_op;
                auto requireScalar = [&](Ty t, const char* what) {
                    if (!isBottom(t) && !isScalarTy(t))
                        fail(std::string("ty_lattice: Cast ") + what + " 需要标量域");
                };
                if (ck >= MC_ANY_TO_I64 && ck <= MC_ANY_TO_BOOL) {
                    if (!isAnyTy(aT) && !isBottom(aT))
                        fail("ty_lattice: any->typed Cast 的源必须是 Any");
                    requireScalar(rvTy, "目标");
                } else if (ck >= MC_I64_TO_ANY && ck <= MC_BOOL_TO_ANY) {
                    requireScalar(aT, "标量->any 源");
                    if (!isAnyTy(rvTy)) fail("ty_lattice: 标量->any Cast 的目标必须是 Any");
                } else if (ck == MC_ANY_TO_ANY) {
                    if (!isAnyTy(aT)) fail("ty_lattice: any->any Cast 源必须是 Any");
                } else if (ck != MC_NONE) {
                    requireScalar(aT, "源");
                    requireScalar(rvTy, "目标");
                }
                const_cast<Statement&>(s).rvalue.result_ty = rvTy;
                break;
            }
            default:
                if (!rvTy) rvTy = decl;
                break;
        }
        if (rvTy && !isBottom(rvTy) && !compatible(decl, rvTy)) {
            fail("ty_lattice: l" + std::to_string(dst.local.value) + " 声明类型 " +
                 ty_to_string(decl) + " 与赋值类型 " + ty_to_string(rvTy) + " 不兼容");
        }
    }

    void statement_effect(const Statement& s, const Body& body, Domain& st) const {
        if (s.op == Op::Assign) {
            checkAssign(body, s, st);
            if (s.place.valid() && !s.place.has_projections() &&
                s.place.local.index() < st.types.size()) {
                const Ty r = s.rvalue.result_ty;
                if (r) {
                    st.types[s.place.local.index()] = r;
                } else {
                    st.types[s.place.local.index()] =
                        body.locals[s.place.local].ty;
                }
            }
            return;
        }
        if (s.op == Op::SetDiscriminant) {
            if (s.place.valid() && s.place.local.index() < body.locals.len()) {
                Ty t = body.locals[s.place.local].ty;
                if (!t || !ty_allows_typed_only(t))
                    fail("ty_lattice: SetDiscriminant 需要具体类型（非 Any/Top/Bottom）");
            }
        }
    }

    Domain transfer_edge(const Terminator& t, const Body& body, EdgeKind kind,
                         const Domain& pre) const {
        Domain out = pre;
        if (t.op == Op::Return) {
            if (t.place.valid() && t.place.local.index() < pre.types.size()) {
                Ty st = pre.types[t.place.local.index()];
                if (isBottom(st)) {
                    fail("ty_lattice: Return 返回类型未定义的 l" +
                         std::to_string(t.place.local.value));
                }
            }
        } else if (t.op == Op::Call && kind == EdgeKind::Normal) {
            if (t.place.valid() && !t.place.has_projections() &&
                t.place.local.index() < out.types.size() &&
                t.place.local.index() < body.locals.len()) {
                out.types[t.place.local.index()] = body.locals[t.place.local].ty;
            }
        } else if (t.op == Op::SwitchInt) {
            if (t.place.valid() && t.place.local.index() < pre.types.size()) {
                Ty ct = operandTypeOf(t.place, body, pre);
                if (!isBottom(ct) && !isAnyTy(ct) && ct->kind != TyKind::Bool &&
                    !isScalarTy(ct)) {
                    fail("ty_lattice: SwitchInt 条件类型不支持");
                }
            }
        }
        return out;
    }

    Ty operandTypeOf(Place p, const Body& body, const Domain& st) const {
        Ty t = st.types[p.local.index()];
        if (isBottom(t)) t = body.locals[p.local].ty;
        return t;
    }
};

}  // namespace

void pass_ty_lattice(PassContext& ctx, Body& body) {
    if (!ctx.types) throw MirError("ty_lattice: 缺少 QOT-Ty interner");
    for (uint32_t i = 0; i < body.locals.len(); ++i) {
        Ty t = body.locals[LocalId(i)].ty;
        if (!t) throw MirError("ty_lattice: l" + std::to_string(i) + " 缺少类型声明");
        if (!ctx.types->owns(t))
            throw MirError("ty_lattice: l" + std::to_string(i) + " 类型不在 interner 中");
    }
    LatticeAnalysis analysis;
    analysis.types = ctx.types;
    solve_dataflow(body, analysis);
}

}  // namespace qotc
