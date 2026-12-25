#include "qot/ast_lower.h"

#include <cstdint>
#include <cstdlib>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "qot/mir_ops.h"
#include "qot/mir_rt.h"
#include "qot/ops_gen.h"

namespace qotc {
namespace {

struct LowerError {
    std::string msg;
    uint32_t line = 0;
};

bool isNode(const Slot& s) { return s.tag == Slot::Tag::Node; }
bool isStr(const Slot& s) { return s.tag == Slot::Tag::Str; }
bool isList(const Slot& s) { return s.tag == Slot::Tag::List; }
bool isAnyTy(Ty t) { return t && (t->kind == TyKind::Any || t->kind == TyKind::Top); }

ConstValue defaultConstFor(Ty ty) {
    if (!ty) return ConstValue::make_none();
    switch (ty->kind) {
        case TyKind::Bool: return ConstValue::make_bool(false);
        case TyKind::F32:
        case TyKind::F64: return ConstValue::make_float(0.0);
        case TyKind::I32:
        case TyKind::I64:
        case TyKind::U32:
        case TyKind::U64:
        case TyKind::Ptr: return ConstValue::make_int(0);
        default: return ConstValue::make_none();
    }
}

int scalarToAnyCast(Ty t) {
    switch (t->kind) {
        case TyKind::I64: return MC_I64_TO_ANY;
        case TyKind::I32: return MC_I32_TO_ANY;
        case TyKind::U64: return MC_U64_TO_ANY;
        case TyKind::U32: return MC_U32_TO_ANY;
        case TyKind::F64: return MC_F64_TO_ANY;
        case TyKind::F32: return MC_F32_TO_ANY;
        case TyKind::Bool: return MC_BOOL_TO_ANY;
        default: return MC_NONE;
    }
}

int anyToScalarCast(Ty t) {
    switch (t->kind) {
        case TyKind::I64: return MC_ANY_TO_I64;
        case TyKind::I32: return MC_ANY_TO_I32;
        case TyKind::U64: return MC_ANY_TO_U64;
        case TyKind::U32: return MC_ANY_TO_U64;
        case TyKind::F64: return MC_ANY_TO_F64;
        case TyKind::F32: return MC_ANY_TO_F32;
        case TyKind::Bool: return MC_ANY_TO_BOOL;
        default: return MC_NONE;
    }
}

class Lowerer {
public:
    Lowerer(Ast& ast, TyInterner& tys, MirModule& mod) : ast_(ast), tys_(tys), mod_(mod) {}
    MirLowerResult run(uint32_t root);

private:
    struct FnCtx {
        FuncId func{};
        Body* body = nullptr;
        Ty retTy = nullptr;
        bool isMain = false;
        std::vector<std::pair<std::string, LocalId>> locals;
        BlockId cur{};
        bool terminated = false;
        std::vector<std::pair<BlockId, BlockId>> loops;  // (continue, break)
        std::vector<LocalId> predecl;                     // 函数入口预初始化的用户变量
        struct TryFrame {
            uint32_t slot = kInvalidId;
            bool inCatch = false;
            bool inFinally = false;
            LocalId pendingAction{};  // 仅 finally 帧：0=正常 1=return 2=rethrow
            BlockId finallyB{};
            BlockId afterB{};
        };
        std::vector<TryFrame> tryStack;
        uint32_t nextLandingSlot = 0;
    };

    [[noreturn]] void fail(uint32_t line, const std::string& msg) const { throw LowerError{msg, line}; }

    const Node& node(uint32_t id) const { return ast_.nodeAt(id); }
    const std::vector<Slot>& listOf(uint32_t listId) const { return ast_.listAt(listId); }
    std::string strOf(const Slot& s, uint32_t line) const {
        if (!isStr(s)) fail(line, "AST→MIR: 期望字符串槽");
        return ast_.strAt(s.idx);
    }
    uint32_t nodeIdOf(const Slot& s, uint32_t line) const {
        if (!isNode(s)) fail(line, "AST→MIR: 期望节点槽");
        return s.idx;
    }
    Ty placeTypeOf(Place p) const {
        if (!p.valid() || p.local.index() >= c_->body->locals.len()) return nullptr;
        return c_->body->locals[p.local].ty;
    }

    Ty tyFromName(const std::string& raw, uint32_t line);
    std::string mapTypeName(const std::string& raw, uint32_t line) const;
    bool intFits(Ty ty, int64_t v) const;
    void checkIntRange(Ty ty, int64_t v, uint32_t line);

    BlockId newBlock();
    LocalId newLocal(Ty ty, bool user = false);
    void emit(Statement s);
    void setTerm(Terminator t);
    void emitGoto(BlockId target);
    LocalId lookupLocal(const std::string& name, uint32_t line);
    void bindLocal(const std::string& name, LocalId id);
    Place emitConst(Ty ty, ConstValue cv, Ty resultTy, uint32_t line);
    Place emitCast(Place src, Ty srcTy, Ty dstTy, int castKind, uint32_t line);
    Place emitBinTemp(int opc, Place lv, Place rv, Ty resTy, uint32_t line);
    Place coerce(Place src, Ty srcTy, Ty wantTy, uint32_t line);
    Place toBool(Place p, Ty pty, uint32_t line);
    void emitCopyInto(LocalId dst, Place src, Ty ty, uint32_t line);
    void emitCondBranch(Place condBool, BlockId tB, BlockId fB, uint32_t line);
    Place emitCall(FuncId callee, const std::vector<Place>& args, Ty retTy, bool needResult,
                   uint32_t line);
    Place emitBuiltinCall(const std::string& name, const std::vector<Place>& args, bool needResult,
                          uint32_t line);

    Place lowerExpr(uint32_t nodeId, Ty expected);
    Place lowerArrayLiteral(const Slot& elems, uint32_t line);
    Place lowerDictLiteral(const Slot& entries, uint32_t line);
    std::pair<Place, Place> lowerIndexTarget(uint32_t nodeId);
    void lowerIndexAssign(uint32_t nodeId);
    Place lowerCallNode(uint32_t callNode, bool needResult);
    void lowerStmts(const std::vector<Slot>& stmts);
    void lowerStmt(uint32_t nodeId);
    void lowerIf(uint32_t nodeId);
    void lowerLoop(uint32_t nodeId);
    void lowerFor(uint32_t nodeId);
    void lowerTry(uint32_t nodeId);
    void emitTryLeaveActive(bool all = false);
    void emitReturnWithFinally(uint32_t line);
    Ty branchCommonType(Ty a, Ty b, uint32_t line);
    int binOpCode(const std::string& op, uint32_t line);
    bool constIntOf(uint32_t nodeId, int64_t* out) const;
    void scanTopFuncs(const std::vector<Slot>& stmts);
    void predeclareVar(const std::string& name, Ty ty, uint32_t line);
    void predeclareStmts(const std::vector<Slot>& stmts);
    void emitPreinit();
    void lowerFunction(uint32_t nodeId, FuncId fid);
    void finishFunction(FnCtx& ctx);
    int builtinIdFor(const std::string& name) const;
    FuncId ensureGenericBuiltin(const std::string& name);

    Ast& ast_;
    TyInterner& tys_;
    MirModule& mod_;
    FnCtx* c_ = nullptr;
    std::unordered_map<uint32_t, FuncId> funcNodeToId_;
    std::unordered_map<std::string, int> builtins_;
};

std::string Lowerer::mapTypeName(const std::string& raw, uint32_t line) const {
    if (raw == "i32" || raw == "u32" || raw == "i64" || raw == "u64" || raw == "f32" ||
        raw == "f64" || raw == "bool" || raw == "ptr" || raw == "any") {
        return raw;
    }
    if (raw == "number_t" || raw == "string_t" || raw == "boolean_t" || raw == "array_t" ||
        raw == "object_t" || raw == "any_t") {
        return "any";
    }
    // `str/arr/dict` 等可鉴符堆对象类型本轮尚未进入 QOT-MIR 子集
    fail(line, "AST→MIR: Round 2 子集暂不支持类型 '" + raw + "'");
}

Ty Lowerer::tyFromName(const std::string& raw, uint32_t line) {
    const std::string name = mapTypeName(raw, line);
    if (name == "i32") return tys_.i32();
    if (name == "u32") return tys_.u32();
    if (name == "i64") return tys_.i64();
    if (name == "u64") return tys_.u64();
    if (name == "f32") return tys_.f32();
    if (name == "f64") return tys_.f64();
    if (name == "bool") return tys_.bool_();
    if (name == "ptr") return tys_.ptr();
    return tys_.any();
}

bool Lowerer::intFits(Ty ty, int64_t v) const {
    switch (ty->kind) {
        case TyKind::I32:
            return v >= std::numeric_limits<int32_t>::min() &&
                   v <= std::numeric_limits<int32_t>::max();
        case TyKind::U32:
            return v >= 0 && static_cast<uint64_t>(v) <= 0xffffffffULL;
        case TyKind::I64:
            return true;
        case TyKind::U64:
            return v >= 0;
        case TyKind::Bool:
            return v == 0 || v == 1;
        default:
            return false;
    }
}

void Lowerer::checkIntRange(Ty ty, int64_t v, uint32_t line) {
    if (!intFits(ty, v)) {
        fail(line, "AST→MIR: 常量 " + std::to_string(v) + " 超出 " + ty_to_string(ty) + " 范围");
    }
}

BlockId Lowerer::newBlock() {
    BlockId id = c_->body->blocks.push(BlockData{});
    c_->body->preds.emplace_back();
    return id;
}

LocalId Lowerer::newLocal(Ty ty, bool user) {
    LocalDecl d;
    d.ty = ty;
    d.is_user = user;
    return c_->body->locals.push(d);
}

void Lowerer::emit(Statement s) {
    if (c_->terminated) return;
    c_->body->blocks[c_->cur].statements.push_back(std::move(s));
}

void Lowerer::setTerm(Terminator t) {
    if (c_->terminated) return;
    c_->body->blocks[c_->cur].terminator = std::move(t);
    c_->terminated = true;
}

void Lowerer::emitGoto(BlockId target) {
    Terminator t;
    t.op = Op::Goto;
    t.target = target;
    setTerm(std::move(t));
}

LocalId Lowerer::lookupLocal(const std::string& name, uint32_t line) {
    for (auto it = c_->locals.rbegin(); it != c_->locals.rend(); ++it) {
        if (it->first == name) return it->second;
    }
    if (!c_->isMain) {
        fail(line, "AST→MIR: Round 2 子集暂不支持函数引用全局变量 '" + name + "'");
    }
    fail(line, "AST→MIR: 未定义变量 '" + name + "'");
}

void Lowerer::bindLocal(const std::string& name, LocalId id) {
    for (auto& kv : c_->locals) {
        if (kv.first == name) {
            kv.second = id;
            return;
        }
    }
    c_->locals.emplace_back(name, id);
}

Place Lowerer::emitConst(Ty ty, ConstValue cv, Ty resultTy, uint32_t line) {
    LocalId dst = newLocal(ty);
    Statement s;
    s.op = Op::Assign;
    s.place = Place::of(dst);
    s.rvalue.op = Op::Const;
    s.rvalue.constant = c_->body->consts.push(std::move(cv));
    s.rvalue.result_ty = resultTy ? resultTy : ty;
    s.span.line = line;
    emit(std::move(s));
    return Place::of(dst);
}

Place Lowerer::emitCast(Place src, Ty srcTy, Ty dstTy, int castKind, uint32_t line) {
    (void)srcTy;
    LocalId dst = newLocal(dstTy);
    Statement s;
    s.op = Op::Assign;
    s.place = Place::of(dst);
    s.rvalue.op = Op::Cast;
    s.rvalue.a = src;
    s.rvalue.un_op = castKind;
    s.rvalue.result_ty = dstTy;
    s.span.line = line;
    emit(std::move(s));
    return Place::of(dst);
}

Place Lowerer::emitBinTemp(int opc, Place lv, Place rv, Ty resTy, uint32_t line) {
    LocalId dst = newLocal(resTy);
    Statement s;
    s.op = Op::Assign;
    s.place = Place::of(dst);
    s.rvalue.op = Op::Bin;
    s.rvalue.bin_op = opc;
    s.rvalue.a = lv;
    s.rvalue.b = rv;
    s.rvalue.result_ty = resTy;
    s.span.line = line;
    emit(std::move(s));
    return Place::of(dst);
}

Place Lowerer::coerce(Place src, Ty srcTy, Ty wantTy, uint32_t line) {
    if (srcTy == wantTy) return src;
    if (isAnyTy(wantTy)) {
        if (isAnyTy(srcTy)) return src;
        const int ck = scalarToAnyCast(srcTy);
        if (ck == MC_NONE) fail(line, "AST→MIR: 无法装箱类型 " + ty_to_string(srcTy));
        return emitCast(src, srcTy, wantTy, ck, line);
    }
    if (isAnyTy(srcTy)) {
        if (wantTy->kind == TyKind::U32) {
            Place tmp = emitCast(src, srcTy, tys_.i64(), MC_ANY_TO_I64, line);
            return emitCast(tmp, tys_.i64(), wantTy, MC_I64_TO_U32, line);
        }
        const int ck = anyToScalarCast(wantTy);
        if (ck == MC_NONE) fail(line, "AST→MIR: 无法从 any 转换为 " + ty_to_string(wantTy));
        return emitCast(src, srcTy, wantTy, ck, line);
    }
    int ck = MC_NONE;
    if (srcTy->kind == TyKind::I32 && wantTy->kind == TyKind::I64) ck = MC_I32_TO_I64;
    else if (srcTy->kind == TyKind::U32 && wantTy->kind == TyKind::U64) ck = MC_U32_TO_U64;
    else if (srcTy->kind == TyKind::U32 && wantTy->kind == TyKind::I64) ck = MC_U32_TO_I64;
    else if (srcTy->kind == TyKind::F32 && wantTy->kind == TyKind::F64) ck = MC_F32_TO_F64;
    if (ck == MC_NONE) {
        fail(line, "AST→MIR: 类型不匹配（" + ty_to_string(srcTy) + " → " + ty_to_string(wantTy) +
                       "），需要显式转换");
    }
    return emitCast(src, srcTy, wantTy, ck, line);
}

Place Lowerer::toBool(Place p, Ty pty, uint32_t line) {
    if (pty->kind == TyKind::Bool) return p;
    if (isAnyTy(pty)) return emitCast(p, pty, tys_.bool_(), MC_ANY_TO_BOOL, line);
    if (pty->kind == TyKind::F32 || pty->kind == TyKind::F64) {
        Place zero = emitConst(pty, ConstValue::make_float(0.0), pty, line);
        LocalId dst = newLocal(tys_.bool_());
        Statement s;
        s.op = Op::Assign;
        s.place = Place::of(dst);
        s.rvalue.op = Op::Bin;
        s.rvalue.bin_op = MB_NE;
        s.rvalue.a = p;
        s.rvalue.b = zero;
        s.rvalue.result_ty = tys_.bool_();
        s.span.line = line;
        emit(std::move(s));
        return Place::of(dst);
    }
    return emitCast(p, pty, tys_.bool_(), MC_I64_TO_BOOL, line);
}

void Lowerer::emitCopyInto(LocalId dst, Place src, Ty ty, uint32_t line) {
    Statement s;
    s.op = Op::Assign;
    s.place = Place::of(dst);
    s.rvalue.op = Op::Copy;
    s.rvalue.a = src;
    s.rvalue.result_ty = ty;
    s.span.line = line;
    emit(std::move(s));
}

void Lowerer::emitCondBranch(Place condBool, BlockId tB, BlockId fB, uint32_t line) {
    const ConstId trueC = c_->body->consts.push(ConstValue::make_bool(true));
    SwitchCase sc;
    sc.value = trueC;
    sc.target = tB;
    const uint32_t off = static_cast<uint32_t>(c_->body->switch_cases.size());
    c_->body->switch_cases.push_back(sc);
    Terminator t;
    t.op = Op::SwitchInt;
    t.place = condBool;
    t.cases_off = off;
    t.cases_n = 1;
    t.otherwise = fB;
    t.span.line = line;
    setTerm(std::move(t));
}

Place Lowerer::emitCall(FuncId callee, const std::vector<Place>& args, Ty retTy, bool needResult,
                        uint32_t line) {
    const uint32_t off = static_cast<uint32_t>(c_->body->operand_pool.size());
    for (const Place& p : args) c_->body->operand_pool.push_back(p);
    Terminator t;
    t.op = Op::Call;
    t.callee = callee;
    t.operands.off = off;
    t.operands.n = static_cast<uint32_t>(args.size());
    Place dst;
    if (needResult) {
        LocalId d = newLocal(retTy);
        dst = Place::of(d);
        t.place = dst;
    }
    t.target = newBlock();
    t.span.line = line;
    setTerm(std::move(t));
    c_->cur = t.target;
    c_->terminated = false;
    return dst;
}

Place Lowerer::emitBuiltinCall(const std::string& name, const std::vector<Place>& args,
                               bool needResult, uint32_t line) {
    FuncId callee = mod_.find("builtin:" + name);
    if (!callee.valid()) fail(line, "内部错误: 内建未注册: " + name);
    std::vector<Place> dyn;
    dyn.reserve(args.size());
    for (const Place& p : args) dyn.push_back(coerce(p, placeTypeOf(p), tys_.any(), line));
    return emitCall(callee, dyn, tys_.any(), needResult, line);
}

int Lowerer::binOpCode(const std::string& op, uint32_t line) {
    if (op == "+") return MB_ADD;
    if (op == "-") return MB_SUB;
    if (op == "*") return MB_MUL;
    if (op == "/") return MB_DIV;
    if (op == "%") return MB_MOD;
    if (op == "^") return MB_POW;
    if (op == ">") return MB_GT;
    if (op == "<") return MB_LT;
    if (op == ">=") return MB_GE;
    if (op == "<=") return MB_LE;
    if (op == "==") return MB_EQ;
    if (op == "!=") return MB_NE;
    if (op == "&&") return MB_AND;
    if (op == "||") return MB_OR;
    if (op == "&") return MB_BITAND;
    if (op == "|") return MB_BITOR;
    if (op == "^^") return MB_BITXOR;
    if (op == "<<") return MB_SHL;
    if (op == ">>") return MB_SHR;
    fail(line, "AST→MIR: 未支持二元运算符 '" + op + "'");
}

Ty Lowerer::branchCommonType(Ty a, Ty b, uint32_t line) {
    if (a == b) return a;
    if (isAnyTy(a) || isAnyTy(b)) return tys_.any();
    Ty j = tys_.join(a, b);
    if (j && j->kind != TyKind::Top && j->kind != TyKind::Any) return j;
    fail(line, "AST→MIR: 分支结果类型不一致（" + ty_to_string(a) + " / " + ty_to_string(b) + "）");
}

Place Lowerer::lowerArrayLiteral(const Slot& elems, uint32_t line) {
    std::vector<Place> args;
    if (isList(elems)) {
        for (const Slot& s : listOf(elems.idx)) {
            Place p = lowerExpr(nodeIdOf(s, line), nullptr);
            args.push_back(coerce(p, placeTypeOf(p), tys_.any(), line));
        }
    }
    return emitBuiltinCall("$arr_new", args, true, line);
}

Place Lowerer::lowerDictLiteral(const Slot& entries, uint32_t line) {
    std::vector<Place> args;
    if (isList(entries)) {
        for (const Slot& s : listOf(entries.idx)) {
            const Node& en = node(nodeIdOf(s, line));
            if (en.kind != NodeKind::DictEntry) fail(line, "AST→MIR: 字典条目应为 DictEntry");
            Place k = lowerExpr(nodeIdOf(en.f[0], en.line), nullptr);
            Place v = lowerExpr(nodeIdOf(en.f[1], en.line), nullptr);
            args.push_back(coerce(k, placeTypeOf(k), tys_.any(), line));
            args.push_back(coerce(v, placeTypeOf(v), tys_.any(), line));
        }
    }
    return emitBuiltinCall("$dict_new", args, true, line);
}

std::pair<Place, Place> Lowerer::lowerIndexTarget(uint32_t nodeId) {
    const Node& n = node(nodeId);
    if (n.kind == NodeKind::ArrayIndex) {
        LocalId base = lookupLocal(strOf(n.f[0], n.line), n.line);
        Place b = coerce(Place::of(base), c_->body->locals[base].ty, tys_.any(), n.line);
        Place idx = lowerExpr(nodeIdOf(n.f[1], n.line), nullptr);
        idx = coerce(idx, placeTypeOf(idx), tys_.any(), n.line);
        return {b, idx};
    }
    if (n.kind == NodeKind::ArrayIndexChain) {
        Place b = lowerExpr(nodeIdOf(n.f[0], n.line), nullptr);
        b = coerce(b, placeTypeOf(b), tys_.any(), n.line);
        Place idx = lowerExpr(nodeIdOf(n.f[1], n.line), nullptr);
        idx = coerce(idx, placeTypeOf(idx), tys_.any(), n.line);
        return {b, idx};
    }
    fail(n.line, "AST→MIR: 下标目标不支持节点 " + std::string(kindName(n.kind)));
}

void Lowerer::lowerIndexAssign(uint32_t nodeId) {
    const Node& n = node(nodeId);
    std::pair<Place, Place> t = lowerIndexTarget(nodeIdOf(n.f[0], n.line));
    Place v = lowerExpr(nodeIdOf(n.f[1], n.line), nullptr);
    v = coerce(v, placeTypeOf(v), tys_.any(), n.line);
    emitBuiltinCall("$index_set", {t.first, t.second, v}, false, n.line);
}

Place Lowerer::lowerExpr(uint32_t nodeId, Ty expected) {
    const Node& n = node(nodeId);
    switch (n.kind) {
        case NodeKind::Literal: {
            const Slot& v = n.f[0];
            Ty ty = expected ? expected : tys_.any();
            if (!isAnyTy(ty)) {
                if (v.tag == Slot::Tag::Int) {
                    if (ty->kind == TyKind::F32 || ty->kind == TyKind::F64)
                        return emitConst(ty, ConstValue::make_float((double)v.ival), ty, n.line);
                    checkIntRange(ty, v.ival, n.line);
                    return emitConst(ty, ConstValue::make_int(v.ival), ty, n.line);
                }
                if (v.tag == Slot::Tag::BigInt) {
                    // 与旧管线 bytecode.cpp:1304 同口径：BigInt 按 double 落入常量池，
                    // 避免 strtoll 饱和把 -9223372036854775808 变成 -...807。
                    const std::string& txt = ast_.strAt(v.idx);
                    double dv = std::strtod(txt.c_str(), nullptr);
                    if (ty->kind == TyKind::F32 || ty->kind == TyKind::F64)
                        return emitConst(ty, ConstValue::make_float(dv), ty, n.line);
                    fail(n.line, "AST→MIR: 大整数常量超出 i64 范围");
                }
                if (v.tag == Slot::Tag::Bool) {
                    if (ty->kind != TyKind::Bool)
                        fail(n.line, "AST→MIR: bool 字面量与目标类型不符: " + ty_to_string(ty));
                    return emitConst(ty, ConstValue::make_bool(v.ival != 0), ty, n.line);
                }
                if (v.tag == Slot::Tag::Float) {
                    if (ty->kind != TyKind::F32 && ty->kind != TyKind::F64)
                        fail(n.line, "AST→MIR: 浮点字面量不能作为 " + ty_to_string(ty));
                    return emitConst(ty, ConstValue::make_float(v.fval), ty, n.line);
                }
                if (v.tag == Slot::Tag::Null && ty->kind == TyKind::Ptr)
                    return emitConst(ty, ConstValue::make_int(0), ty, n.line);
                fail(n.line, "AST→MIR: 字面量与目标类型 " + ty_to_string(ty) + " 不匹配");
            }
            ConstValue cv;
            switch (v.tag) {
                case Slot::Tag::Int: cv = ConstValue::make_int(v.ival); break;
                case Slot::Tag::BigInt:
                    cv = ConstValue::make_float(std::strtod(ast_.strAt(v.idx).c_str(), nullptr));
                    break;
                case Slot::Tag::Float: cv = ConstValue::make_float(v.fval); break;
                case Slot::Tag::Bool: cv = ConstValue::make_bool(v.ival != 0); break;
                case Slot::Tag::Str: cv = ConstValue::make_str(ast_.strAt(v.idx)); break;
                case Slot::Tag::Null: cv = ConstValue::make_none(); break;
                default: fail(n.line, "AST→MIR: 不支持的动态字面量");
            }
            return emitConst(tys_.any(), std::move(cv), tys_.any(), n.line);
        }
        case NodeKind::Identifier: {
            const std::string name = strOf(n.f[0], n.line);
            LocalId id = lookupLocal(name, n.line);
            Ty ty = c_->body->locals[id].ty;
            LocalId tmp = newLocal(ty);
            emitCopyInto(tmp, Place::of(id), ty, n.line);
            Place p = Place::of(tmp);
            if (expected) p = coerce(p, ty, expected, n.line);
            return p;
        }
        case NodeKind::Parenthesized:
            return lowerExpr(nodeIdOf(n.f[0], n.line), expected);
        case NodeKind::BinaryOp: {
            const std::string op = strOf(n.f[0], n.line);
            const uint32_t lhsNode = nodeIdOf(n.f[1], n.line);
            const uint32_t rhsNode = nodeIdOf(n.f[2], n.line);
            const int opc = binOpCode(op, n.line);
            const bool arith = (opc == MB_ADD || opc == MB_SUB || opc == MB_MUL ||
                                opc == MB_DIV || opc == MB_MOD || opc == MB_POW ||
                                opc == MB_BITAND || opc == MB_BITOR || opc == MB_BITXOR ||
                                opc == MB_SHL || opc == MB_SHR);
            Ty opExpand = nullptr;
            if (arith && expected && !isAnyTy(expected)) opExpand = expected;
            Place lv = lowerExpr(lhsNode, opExpand);
            Place rv = lowerExpr(rhsNode, opExpand);
            Ty lty = placeTypeOf(lv);
            Ty rty = placeTypeOf(rv);

            if (opc >= MB_GT && opc <= MB_NE) {
                if (isAnyTy(lty) || isAnyTy(rty)) {
                    lv = coerce(lv, lty, tys_.any(), n.line);
                    rv = coerce(rv, rty, tys_.any(), n.line);
                    Ty rt = (expected && expected->kind == TyKind::Bool) ? tys_.bool_() : tys_.any();
                    if (rt->kind == TyKind::Bool) {
                        Place dyn = emitBinTemp(opc, lv, rv, tys_.any(), n.line);
                        return emitCast(dyn, tys_.any(), tys_.bool_(), MC_ANY_TO_BOOL, n.line);
                    }
                    return emitBinTemp(opc, lv, rv, tys_.any(), n.line);
                }
                Ty ct = branchCommonType(lty, rty, n.line);
                lv = coerce(lv, lty, ct, n.line);
                rv = coerce(rv, rty, ct, n.line);
                return emitBinTemp(opc, lv, rv, tys_.bool_(), n.line);
            }
            if (opc == MB_AND || opc == MB_OR) {
                if (isAnyTy(lty) || isAnyTy(rty)) {
                    lv = coerce(lv, lty, tys_.any(), n.line);
                    rv = coerce(rv, rty, tys_.any(), n.line);
                    return emitBinTemp(opc, lv, rv, tys_.any(), n.line);
                }
                lv = coerce(lv, lty, tys_.bool_(), n.line);
                rv = coerce(rv, rty, tys_.bool_(), n.line);
                return emitBinTemp(opc, lv, rv, tys_.bool_(), n.line);
            }
            if (opc >= MB_BITAND && opc <= MB_SHR) {
                if (isAnyTy(lty) || isAnyTy(rty)) {
                    lv = coerce(lv, lty, tys_.any(), n.line);
                    rv = coerce(rv, rty, tys_.any(), n.line);
                    return emitBinTemp(opc, lv, rv, tys_.any(), n.line);
                }
                Ty ct = branchCommonType(lty, rty, n.line);
                lv = coerce(lv, lty, ct, n.line);
                rv = coerce(rv, rty, ct, n.line);
                return emitBinTemp(opc, lv, rv, ct, n.line);
            }
            if (isAnyTy(lty) || isAnyTy(rty)) {
                lv = coerce(lv, lty, tys_.any(), n.line);
                rv = coerce(rv, rty, tys_.any(), n.line);
                return emitBinTemp(opc, lv, rv, tys_.any(), n.line);
            }
            if (opc == MB_DIV || opc == MB_POW) {
                lv = coerce(lv, lty, tys_.f64(), n.line);
                rv = coerce(rv, rty, tys_.f64(), n.line);
                return emitBinTemp(opc, lv, rv, tys_.f64(), n.line);
            }
            Ty ct = branchCommonType(lty, rty, n.line);
            lv = coerce(lv, lty, ct, n.line);
            rv = coerce(rv, rty, ct, n.line);
            return emitBinTemp(opc, lv, rv, ct, n.line);
        }
        case NodeKind::UnaryOp: {
            const std::string op = strOf(n.f[0], n.line);
            int uop = -1;
            if (op == "-" || op == "UMINUS") uop = MU_NEG;
            else if (op == "!" || op == "NOT") uop = MU_NOT;
            else if (op == "~" || op == "BITNOT") uop = MU_BITNOT;
            else fail(n.line, "AST→MIR: 未支持一元运算符 '" + op + "'");
            Ty opExp = (uop == MU_NEG && expected && !isAnyTy(expected)) ? expected : nullptr;
            Place v = lowerExpr(nodeIdOf(n.f[1], n.line), opExp);
            Ty vt = placeTypeOf(v);
            Ty outTy = nullptr;
            if (uop == MU_NOT) outTy = isAnyTy(vt) ? tys_.any() : tys_.bool_();
            else outTy = isAnyTy(vt) ? tys_.any() : (expected ? expected : vt);
            if (!isAnyTy(vt) && !isAnyTy(outTy) && vt != outTy) {
                v = coerce(v, vt, outTy, n.line);
                vt = outTy;
            }
            LocalId dst = newLocal(outTy);
            Statement s;
            s.op = Op::Assign;
            s.place = Place::of(dst);
            s.rvalue.op = Op::Un;
            s.rvalue.un_op = uop;
            s.rvalue.a = v;
            s.rvalue.result_ty = outTy;
            s.span.line = n.line;
            emit(std::move(s));
            return Place::of(dst);
        }
        case NodeKind::TernaryExpr: {
            Place cond = lowerExpr(nodeIdOf(n.f[0], n.line), nullptr);
            Place condB = toBool(cond, placeTypeOf(cond), n.line);
            BlockId thenB = newBlock();
            BlockId elseB = newBlock();
            BlockId mergeB = newBlock();
            emitCondBranch(condB, thenB, elseB, n.line);
            Ty resTy = expected ? expected : tys_.any();
            LocalId res = newLocal(resTy);
            c_->cur = thenB;
            c_->terminated = false;
            Place tv = lowerExpr(nodeIdOf(n.f[1], n.line), expected);
            tv = coerce(tv, placeTypeOf(tv), resTy, n.line);
            emitCopyInto(res, tv, resTy, n.line);
            if (!c_->terminated) emitGoto(mergeB);
            c_->cur = elseB;
            c_->terminated = false;
            Place ev = lowerExpr(nodeIdOf(n.f[2], n.line), expected);
            ev = coerce(ev, placeTypeOf(ev), resTy, n.line);
            emitCopyInto(res, ev, resTy, n.line);
            if (!c_->terminated) emitGoto(mergeB);
            c_->cur = mergeB;
            c_->terminated = false;
            return Place::of(res);
        }
        case NodeKind::FunctionCall:
            return lowerCallNode(nodeId, true);
        case NodeKind::Array:
            return lowerArrayLiteral(n.f[0], n.line);
        case NodeKind::Dict:
            return lowerDictLiteral(n.f[0], n.line);
        case NodeKind::ArrayIndex:
        case NodeKind::ArrayIndexChain: {
            std::pair<Place, Place> t = lowerIndexTarget(nodeId);
            return emitBuiltinCall("$index_get", {t.first, t.second}, true, n.line);
        }
        default:
            fail(n.line, std::string("AST→MIR: 子集暂不支持表达式节点 ") + kindName(n.kind));
    }
}

int Lowerer::builtinIdFor(const std::string& name) const {
    auto it = builtins_.find(name);
    return it == builtins_.end() ? 0 : it->second;
}

FuncId Lowerer::ensureGenericBuiltin(const std::string& name) {
    const std::string key = "builtin:" + name;
    FuncId fid = mod_.find(key);
    if (fid.valid()) return fid;
    FnSig sig;
    sig.ret = tys_.any();
    sig.variadic = true;
    sig.params.push_back(tys_.any());
    return mod_.add_builtin(QMIR_BI_BY_NAME, key, sig);
}

Place Lowerer::lowerCallNode(uint32_t callNode, bool needResult) {
    const Node& n = node(callNode);
    const std::string name = strOf(n.f[0], n.line);
    std::vector<uint32_t> argNodes;
    if (isList(n.f[1])) {
        for (const Slot& a : listOf(n.f[1].idx)) argNodes.push_back(nodeIdOf(a, n.line));
    }

    // 显式转换内建
    if (name == "to_i64" || name == "to_i32" || name == "to_u64" || name == "to_f64" ||
        name == "to_f32" || name == "to_bool" || name == "to_any") {
        if (argNodes.size() != 1) fail(n.line, name + " 需要 1 个实参");
        Place a = lowerExpr(argNodes[0], nullptr);
        Ty at = placeTypeOf(a);
        if (name == "to_any") return coerce(a, at, tys_.any(), n.line);
        Ty dst = (name == "to_i64") ? tys_.i64()
                 : (name == "to_i32") ? tys_.i32()
                 : (name == "to_u64") ? tys_.u64()
                 : (name == "to_f64") ? tys_.f64()
                 : (name == "to_f32") ? tys_.f32()
                                      : tys_.bool_();
        if (at == dst) return a;
        if (isAnyTy(at)) {
            int ck = anyToScalarCast(dst);
            if (dst->kind == TyKind::U32) {
                Place tmp = emitCast(a, at, tys_.i64(), MC_ANY_TO_I64, n.line);
                return emitCast(tmp, tys_.i64(), dst, MC_I64_TO_U32, n.line);
            }
            return emitCast(a, at, dst, ck, n.line);
        }
        // 标量之间显式转换：先装箱走 any->typed 边界（语义统一：带检查）
        Place boxed = coerce(a, at, tys_.any(), n.line);
        if (dst->kind == TyKind::U32) {
            Place tmp = emitCast(boxed, tys_.any(), tys_.i64(), MC_ANY_TO_I64, n.line);
            return emitCast(tmp, tys_.i64(), dst, MC_I64_TO_U32, n.line);
        }
        return emitCast(boxed, tys_.any(), dst, anyToScalarCast(dst), n.line);
    }

    // int_div / int_mod：标量 typed 整数走 checked 原生语义（除零确定性中止）；
    // 动态域走既有内建哨兵语义。
    if (name == "int_div" || name == "int_mod") {
        if (argNodes.size() != 2) fail(n.line, name + " 需要 2 个实参");
        Place a = lowerExpr(argNodes[0], nullptr);
        Place b = lowerExpr(argNodes[1], nullptr);
        Ty at = placeTypeOf(a);
        Ty bt = placeTypeOf(b);
        auto isIntTy = [](Ty t) {
            return t && (t->kind == TyKind::I32 || t->kind == TyKind::U32 ||
                         t->kind == TyKind::I64 || t->kind == TyKind::U64);
        };
        if (!isAnyTy(at) && !isAnyTy(bt)) {
            if (!isIntTy(at) || !isIntTy(bt))
                fail(n.line, name + " 标量实参必须是整数类型");
            Ty ct = branchCommonType(at, bt, n.line);
            a = coerce(a, at, ct, n.line);
            b = coerce(b, bt, ct, n.line);
            return emitBinTemp(name == "int_div" ? MB_IDIV : MB_IMOD, a, b, ct, n.line);
        }
        Place ba = coerce(a, at, tys_.any(), n.line);
        Place bb = coerce(b, bt, tys_.any(), n.line);
        FuncId callee = mod_.find("builtin:" + name);
        if (!callee.valid()) fail(n.line, "内部错误: 内建未注册: " + name);
        return emitCall(callee, {ba, bb}, tys_.any(), needResult, n.line);
    }

    const int bi = builtinIdFor(name);
    if (bi != 0) {
        std::vector<Place> args;
        for (uint32_t an : argNodes) {
            Place p = lowerExpr(an, nullptr);
            p = coerce(p, placeTypeOf(p), tys_.any(), n.line);
            args.push_back(p);
        }
        FuncId callee = mod_.find("builtin:" + name);
        if (!callee.valid()) fail(n.line, "内部错误: 内建未注册: " + name);
        if (bi == QMIR_BI_OUTPUT) {
            // output 返回 none（V16），可被嵌套调用（如 output(output(7)) → 7 / null）
            return emitCall(callee, args, tys_.any(), needResult, n.line);
        }
        return emitCall(callee, args, tys_.any(), needResult, n.line);
    }

    // builtins.toml 全量内建（qotmir_builtin_exists 由 gen_mir_builtins.py 生成）
    if (qotmir_builtin_exists(name.c_str())) {
        FuncId callee = ensureGenericBuiltin(name);
        std::vector<Place> args;
        for (uint32_t an : argNodes) {
            Place p = lowerExpr(an, nullptr);
            p = coerce(p, placeTypeOf(p), tys_.any(), n.line);
            args.push_back(p);
        }
        return emitCall(callee, args, tys_.any(), needResult, n.line);
    }

    FuncId fid = mod_.find(name);
    if (!fid.valid()) fail(n.line, "AST→MIR: Round 2 子集未支持函数/内建 '" + name + "'");
    const FuncDecl& fd = mod_.func(fid);
    if (argNodes.size() != fd.sig.params.size()) {
        fail(n.line, "AST→MIR: 调用 " + name + " 实参数量不匹配（需要 " +
                         std::to_string(fd.sig.params.size()) + "，实际 " +
                         std::to_string(argNodes.size()) + "）");
    }
    std::vector<Place> args;
    args.reserve(argNodes.size());
    for (size_t i = 0; i < argNodes.size(); ++i) {
        Ty want = fd.sig.params[i];
        Place p = lowerExpr(argNodes[i], want);
        p = coerce(p, placeTypeOf(p), want, n.line);
        args.push_back(p);
    }
    const Ty rt = fd.sig.ret ? fd.sig.ret : tys_.any();
    const bool voidRet = rt->kind == TyKind::None;
    return emitCall(fid, args, rt, needResult && !voidRet, n.line);
}

void Lowerer::lowerStmts(const std::vector<Slot>& stmts) {
    for (const Slot& st : stmts) {
        if (c_->terminated) break;
        if (!isNode(st)) continue;
        lowerStmt(st.idx);
    }
}

void Lowerer::lowerStmt(uint32_t nodeId) {
    const Node& n = node(nodeId);
    switch (n.kind) {
        case NodeKind::Annotation:
            return;
        case NodeKind::ArrayDeclaration: {
            const std::string name = strOf(n.f[0], n.line);
            LocalId id = lookupLocal(name, n.line);
            Place v = lowerArrayLiteral(n.f[1], n.line);
            emitCopyInto(id, v, c_->body->locals[id].ty, n.line);
            return;
        }
        case NodeKind::DictDeclaration: {
            const std::string name = strOf(n.f[0], n.line);
            LocalId id = lookupLocal(name, n.line);
            Place v = lowerDictLiteral(n.f[1], n.line);
            emitCopyInto(id, v, c_->body->locals[id].ty, n.line);
            return;
        }
        case NodeKind::VarDeclaration:
        case NodeKind::ConstDeclaration: {
            const std::string name = strOf(n.f[0], n.line);
            LocalId id = lookupLocal(name, n.line);
            Ty ty = c_->body->locals[id].ty;
            if (ty->kind != TyKind::Any && ty->kind != TyKind::Top) {
                fail(n.line, "变量 '" + name + "' 声明类型冲突（前置声明为 " + ty_to_string(ty) + "）");
            }
            if (isNode(n.f[1])) {
                Place v = lowerExpr(n.f[1].idx, nullptr);
                v = coerce(v, placeTypeOf(v), ty, n.line);
                emitCopyInto(id, v, ty, n.line);
            } else {
                Place v = emitConst(ty, ConstValue::make_none(), ty, n.line);
                emitCopyInto(id, v, ty, n.line);
            }
            return;
        }
        case NodeKind::TypedVarDeclaration: {
            const std::string tname = strOf(n.f[0], n.line);
            const std::string name = strOf(n.f[1], n.line);
            Ty ty = tyFromName(tname, n.line);
            LocalId id = lookupLocal(name, n.line);
            if (c_->body->locals[id].ty != ty) {
                fail(n.line, "变量 '" + name + "' 声明类型冲突");
            }
            if (isNode(n.f[2])) {
                Place v = lowerExpr(n.f[2].idx, ty);
                v = coerce(v, placeTypeOf(v), ty, n.line);
                emitCopyInto(id, v, ty, n.line);
            } else {
                Place v = emitConst(ty, defaultConstFor(ty), ty, n.line);
                emitCopyInto(id, v, ty, n.line);
            }
            return;
        }
        case NodeKind::Assignment: {
            const std::string name = strOf(n.f[0], n.line);
            LocalId id = lookupLocal(name, n.line);
            Ty ty = c_->body->locals[id].ty;
            Place v = lowerExpr(nodeIdOf(n.f[1], n.line), ty);
            v = coerce(v, placeTypeOf(v), ty, n.line);
            emitCopyInto(id, v, ty, n.line);
            return;
        }
        case NodeKind::FunctionCallStatement: {
            const uint32_t callNode = nodeIdOf(n.f[0], n.line);
            lowerCallNode(callNode, false);
            return;
        }
        case NodeKind::ArrayAssignment: {
            lowerIndexAssign(nodeId);
            return;
        }
        case NodeKind::ReturnStatement: {
            const Ty rt = c_->retTy;
            const bool isNone = rt && rt->kind == TyKind::None;
            if (!c_->terminated) {
                if (isNode(n.f[0])) {
                    Place v = lowerExpr(n.f[0].idx, isNone ? nullptr : rt);
                    if (!isNone) {
                        v = coerce(v, placeTypeOf(v), rt, n.line);
                        emitCopyInto(LocalId(0), v, rt, n.line);
                    }
                } else if (!isNone) {
                    Place v = emitConst(rt, defaultConstFor(rt), rt, n.line);
                    emitCopyInto(LocalId(0), v, rt, n.line);
                }
                emitReturnWithFinally(n.line);
            }
            return;
        }
        case NodeKind::ThrowStatement: {
            Place v = lowerExpr(nodeIdOf(n.f[0], n.line), nullptr);
            v = coerce(v, placeTypeOf(v), tys_.any(), n.line);
            Terminator t;
            t.op = Op::Throw;
            t.place = v;
            t.span.line = n.line;
            setTerm(std::move(t));
            return;
        }
        case NodeKind::TryStatement:
        case NodeKind::TryFinallyStatement:
            lowerTry(nodeId);
            return;
        case NodeKind::IfStatement:
            lowerIf(nodeId);
            return;
        case NodeKind::WhileStatement:
            lowerLoop(nodeId);
            return;
        case NodeKind::ForStatement:
            lowerFor(nodeId);
            return;
        case NodeKind::StopStatement: {
            if (c_->loops.empty()) fail(n.line, "stop 不在循环内");
            for (const auto& tf : c_->tryStack)
                if (tf.finallyB.valid()) fail(n.line, "try-finally 体内不允许 stop");
            emitTryLeaveActive(true);
            emitGoto(c_->loops.back().second);
            return;
        }
        case NodeKind::ContinueStatement: {
            if (c_->loops.empty()) fail(n.line, "continue 不在循环内");
            for (const auto& tf : c_->tryStack)
                if (tf.finallyB.valid()) fail(n.line, "try-finally 体内不允许 continue");
            emitTryLeaveActive(true);
            emitGoto(c_->loops.back().first);
            return;
        }
        case NodeKind::FuncDeclaration:
        case NodeKind::TypedFuncDeclaration:
            return;
        case NodeKind::RequireStatement:
            fail(n.line, "AST→MIR: require 需先内联（Round 2 子集未接入模块）");
        default:
            fail(n.line, std::string("AST→MIR: Round 2 子集暂不支持语句节点 ") + kindName(n.kind));
    }
}

void Lowerer::lowerIf(uint32_t nodeId) {
    const Node& n = node(nodeId);
    Place cond = lowerExpr(nodeIdOf(n.f[0], n.line), nullptr);
    Place condB = toBool(cond, placeTypeOf(cond), n.line);
    BlockId mergeB = newBlock();
    BlockId thenB = newBlock();
    BlockId nextTestB = newBlock();
    emitCondBranch(condB, thenB, nextTestB, n.line);

    c_->cur = thenB;
    c_->terminated = false;
    if (isList(n.f[1])) lowerStmts(listOf(n.f[1].idx));
    if (!c_->terminated) emitGoto(mergeB);

    c_->cur = nextTestB;
    c_->terminated = false;
    if (isList(n.f[2])) {
        for (const Slot& es : listOf(n.f[2].idx)) {
            if (!isNode(es)) continue;
            const Node& en = node(es.idx);
            Place ec = lowerExpr(nodeIdOf(en.f[0], en.line), nullptr);
            Place ecb = toBool(ec, placeTypeOf(ec), en.line);
            BlockId eThen = newBlock();
            BlockId eNext = newBlock();
            emitCondBranch(ecb, eThen, eNext, en.line);
            c_->cur = eThen;
            c_->terminated = false;
            if (isList(en.f[1])) lowerStmts(listOf(en.f[1].idx));
            if (!c_->terminated) emitGoto(mergeB);
            c_->cur = eNext;
            c_->terminated = false;
        }
    }
    if (isNode(n.f[3])) {
        const Node& el = node(n.f[3].idx);
        if (el.kind == NodeKind::ElseClause && isList(el.f[0])) {
            lowerStmts(listOf(el.f[0].idx));
        }
    }
    if (!c_->terminated) emitGoto(mergeB);
    c_->cur = mergeB;
    c_->terminated = false;
}

void Lowerer::lowerLoop(uint32_t nodeId) {
    const Node& n = node(nodeId);
    BlockId condB = newBlock();
    BlockId bodyB = newBlock();
    BlockId endB = newBlock();
    emitGoto(condB);
    c_->cur = condB;
    c_->terminated = false;
    Place cond = lowerExpr(nodeIdOf(n.f[0], n.line), nullptr);
    Place condBv = toBool(cond, placeTypeOf(cond), n.line);
    emitCondBranch(condBv, bodyB, endB, n.line);
    c_->cur = bodyB;
    c_->terminated = false;
    c_->loops.emplace_back(condB, endB);
    if (isList(n.f[1])) lowerStmts(listOf(n.f[1].idx));
    c_->loops.pop_back();
    if (!c_->terminated) emitGoto(condB);
    c_->cur = endB;
    c_->terminated = false;
}

bool Lowerer::constIntOf(uint32_t nodeId, int64_t* out) const {
    const Node& n = node(nodeId);
    if (n.kind == NodeKind::Literal && n.f[0].tag == Slot::Tag::Int) {
        *out = n.f[0].ival;
        return true;
    }
    if (n.kind == NodeKind::UnaryOp && isStr(n.f[0]) &&
        (ast_.strAt(n.f[0].idx) == "-" || ast_.strAt(n.f[0].idx) == "UMINUS")) {
        int64_t v = 0;
        if (constIntOf(nodeIdOf(n.f[1], n.line), &v)) {
            if (v == std::numeric_limits<int64_t>::min()) {
                *out = v;
                return true;
            }
            *out = -v;
            return true;
        }
    }
    if (n.kind == NodeKind::Parenthesized) return constIntOf(nodeIdOf(n.f[0], n.line), out);
    return false;
}

void Lowerer::lowerFor(uint32_t nodeId) {
    const Node& n = node(nodeId);
    const std::string varName = strOf(n.f[0], n.line);
    const uint32_t rangeNode = nodeIdOf(n.f[1], n.line);
    const Node& rn = node(rangeNode);
    Ty any = tys_.any();
    LocalId varId = lookupLocal(varName, n.line);
    if (c_->body->locals[varId].ty != any)
        fail(n.line, "for 循环变量 '" + varName + "' 与已声明类型冲突");

    // 统一 for-in 脱糖（与 bytecode.py:_compile_for_plain 同律）：
    //   数字 → idx = 0..__iter_len(E)-1，循环变量 = idx
    //   序列 → __for_keys(E) 物化键数组，循环变量 = seq[idx]
    //   dict → 键数组；null/bool → 长度 0
    if (rn.kind != NodeKind::RangeExpr && rn.kind != NodeKind::SteppedExpr) {
        LocalId rangeTmp = newLocal(any);
        Place rp = lowerExpr(rangeNode, nullptr);
        emitCopyInto(rangeTmp, coerce(rp, placeTypeOf(rp), any, n.line), any, n.line);
        Place isnum = emitBuiltinCall("$is_number", {Place::of(rangeTmp)}, true, n.line);
        Place isnumB = toBool(isnum, placeTypeOf(isnum), n.line);
        BlockId numB = newBlock(), seqB = newBlock(), endB = newBlock();
        emitCondBranch(isnumB, numB, seqB, n.line);

        auto emitLoop = [&](Place limitP, bool isNumeric, Place seqP) {
            LocalId idx = newLocal(any);
            emitCopyInto(idx, emitConst(any, ConstValue::make_int(0), any, n.line),
                         any, n.line);
            BlockId condB = newBlock(), bodyB = newBlock(), stepB = newBlock();
            emitGoto(condB);
            c_->cur = condB;
            c_->terminated = false;
            Place cmp = emitBinTemp(MB_LT, Place::of(idx), limitP, any, n.line);
            Place cb = toBool(cmp, any, n.line);
            emitCondBranch(cb, bodyB, endB, n.line);
            c_->cur = bodyB;
            c_->terminated = false;
            if (isNumeric) {
                emitCopyInto(varId, Place::of(idx), any, n.line);
            } else {
                Place elem = emitBuiltinCall("$index_get", {seqP, Place::of(idx)},
                                             true, n.line);
                emitCopyInto(varId, elem, any, n.line);
            }
            c_->loops.emplace_back(stepB, endB);
            if (isList(n.f[2])) lowerStmts(listOf(n.f[2].idx));
            c_->loops.pop_back();
            if (!c_->terminated) emitGoto(stepB);
            c_->cur = stepB;
            c_->terminated = false;
            Place one = emitConst(any, ConstValue::make_int(1), any, n.line);
            Place next = emitBinTemp(MB_ADD, Place::of(idx), one, any, n.line);
            emitCopyInto(idx, next, any, n.line);
            emitGoto(condB);
        };

        c_->cur = numB;
        c_->terminated = false;
        Place numLimit = emitBuiltinCall("$iter_len", {Place::of(rangeTmp)}, true, n.line);
        emitLoop(numLimit, true, Place{});

        c_->cur = seqB;
        c_->terminated = false;
        Place seq = emitBuiltinCall("$for_keys", {Place::of(rangeTmp)}, true, n.line);
        Place seqLimit = emitBuiltinCall("$iter_len", {seq}, true, n.line);
        emitLoop(seqLimit, false, seq);

        c_->cur = endB;
        c_->terminated = false;
        return;
    }

    uint32_t startNode = 0;
    uint32_t endNode = rangeNode;
    bool hasStart = false;
    int64_t stepVal = 1;
    if (rn.kind == NodeKind::RangeExpr) {
        startNode = nodeIdOf(rn.f[0], rn.line);
        endNode = nodeIdOf(rn.f[1], rn.line);
        hasStart = true;
        if (isNode(rn.f[2]) && !constIntOf(rn.f[2].idx, &stepVal))
            fail(rn.line, "for 的 by 步长必须是编译期整数字面量");
    } else if (rn.kind == NodeKind::SteppedExpr) {
        fail(rn.line, "AST→MIR: for ... by ...（非范围形式）暂不支持");
    }
    if (stepVal == 0) fail(n.line, "for 步长不能为 0");

    Place initP = hasStart ? lowerExpr(startNode, nullptr)
                           : emitConst(any, ConstValue::make_int(0), any, n.line);
    initP = coerce(initP, placeTypeOf(initP), any, n.line);
    emitCopyInto(varId, initP, any, n.line);
    Place endP = lowerExpr(endNode, nullptr);
    endP = coerce(endP, placeTypeOf(endP), any, n.line);
    // 与旧管线直译器/AOT 语义一致：RangeExpr 的步进常量是 VT_NUM（double），
    // 因此首轮迭代为起始字面量原值，后续迭代提升为浮点数；非范围 `for (x in N)`
    // 的步进保持整数。
    Place stepP = hasStart ? emitConst(any, ConstValue::make_float(static_cast<double>(stepVal)), any, n.line)
                           : emitConst(any, ConstValue::make_int(stepVal), any, n.line);

    BlockId condB = newBlock();
    BlockId bodyB = newBlock();
    BlockId stepB = newBlock();
    BlockId endB = newBlock();
    emitGoto(condB);
    c_->cur = condB;
    c_->terminated = false;
    Place cmp = emitBinTemp(stepVal > 0 ? MB_LT : MB_GT, Place::of(varId), endP, any, n.line);
    Place condBool = toBool(cmp, any, n.line);
    emitCondBranch(condBool, bodyB, endB, n.line);

    c_->cur = bodyB;
    c_->terminated = false;
    c_->loops.emplace_back(stepB, endB);
    if (isList(n.f[2])) lowerStmts(listOf(n.f[2].idx));
    c_->loops.pop_back();
    if (!c_->terminated) emitGoto(stepB);

    c_->cur = stepB;
    c_->terminated = false;
    Place next = emitBinTemp(MB_ADD, Place::of(varId), stepP, any, n.line);
    emitCopyInto(varId, next, any, n.line);
    emitGoto(condB);

    c_->cur = endB;
    c_->terminated = false;
}

void Lowerer::emitTryLeaveActive(bool all) {
    for (auto it = c_->tryStack.rbegin(); it != c_->tryStack.rend(); ++it) {
        if (it->inCatch || it->inFinally || it->slot == kInvalidId) continue;
        Statement s;
        s.op = Op::TryLeave;
        s.disc = it->slot;
        emit(std::move(s));
        if (!all) break;
    }
}

void Lowerer::emitReturnWithFinally(uint32_t line) {
    (void)line;
    // 找最内层带 finally 的帧：设置 pendingAction=1 后执行 finally，
    // finally 结束后再逐层向外传播 return（finally 内 return 可覆盖）。
    for (auto it = c_->tryStack.rbegin(); it != c_->tryStack.rend(); ++it) {
        if (!it->finallyB.valid() || it->inFinally) continue;
        Place act = emitConst(tys_.i32(), ConstValue::make_int(1), tys_.i32(), line);
        emitCopyInto(it->pendingAction, act, tys_.i32(), line);
        emitTryLeaveActive(true);
        emitGoto(it->finallyB);
        return;
    }
    emitTryLeaveActive(true);
    const Ty rt = c_->retTy;
    const bool isNone = rt && rt->kind == TyKind::None;
    Terminator t;
    t.op = Op::Return;
    t.place = isNone ? Place{} : Place::of(LocalId(0));
    setTerm(std::move(t));
}

void Lowerer::lowerTry(uint32_t nodeId) {
    const Node& n = node(nodeId);
    const bool hasCatch = isList(n.f[2]);
    const bool hasFinally = n.kind == NodeKind::TryFinallyStatement && isList(n.f[3]);
    const uint32_t slotMain = c_->nextLandingSlot++;
    const LocalId hit = newLocal(tys_.bool_());

    BlockId dispatchB = newBlock();
    BlockId tryB = newBlock();
    BlockId tryExitB = newBlock();
    BlockId afterB = newBlock();

    Statement enter;
    enter.op = Op::TryEnter;
    enter.place = Place::of(hit);
    enter.disc = slotMain;
    emit(std::move(enter));
    emitCondBranch(Place::of(hit), dispatchB, tryB, n.line);

    // ---- try body ----
    c_->cur = tryB;
    c_->terminated = false;
    FnCtx::TryFrame mainFrame;
    mainFrame.slot = slotMain;
    if (hasFinally) {
        mainFrame.pendingAction = newLocal(tys_.i32(), true);
        mainFrame.finallyB = newBlock();
        mainFrame.afterB = afterB;
    }
    c_->tryStack.push_back(mainFrame);
    if (isList(n.f[0])) lowerStmts(listOf(n.f[0].idx));
    c_->tryStack.pop_back();
    if (!c_->terminated) {
        emitTryLeaveActive();
        emitGoto(tryExitB);
    }

    // ---- dispatch (unwind from try body; landing already popped by qot_ljmp) ----
    c_->cur = dispatchB;
    c_->terminated = false;
    {
        Statement lv;
        lv.op = Op::TryLeave;
        lv.disc = slotMain;
        emit(std::move(lv));
    }
    if (hasCatch) {
        if (isStr(n.f[1])) {
            const LocalId cv = lookupLocal(ast_.strAt(n.f[1].idx), n.line);
            Statement s;
            s.op = Op::Assign;
            s.place = Place::of(cv);
            s.rvalue.op = Op::Thrown;
            s.rvalue.result_ty = tys_.any();
            s.span.line = n.line;
            emit(std::move(s));
        }
        uint32_t slotCatch = slotMain;
        if (hasFinally) {
            // catch 体自身抛异常时也要执行 finally 再重抛
            slotCatch = c_->nextLandingSlot++;
            const LocalId hitC = newLocal(tys_.bool_());
            BlockId catchUnwindB = newBlock();
            BlockId catchBodyB = newBlock();
            Statement ce;
            ce.op = Op::TryEnter;
            ce.place = Place::of(hitC);
            ce.disc = slotCatch;
            emit(std::move(ce));
            emitCondBranch(Place::of(hitC), catchUnwindB, catchBodyB, n.line);

            c_->cur = catchUnwindB;
            c_->terminated = false;
            {
                Statement lv;
                lv.op = Op::TryLeave;
                lv.disc = slotCatch;
                emit(std::move(lv));
            }
            Place act2 = emitConst(tys_.i32(), ConstValue::make_int(2), tys_.i32(), n.line);
            emitCopyInto(mainFrame.pendingAction, act2, tys_.i32(), n.line);
            emitGoto(mainFrame.finallyB);

            c_->cur = catchBodyB;
            c_->terminated = false;
        }
        FnCtx::TryFrame cf = mainFrame;
        cf.slot = slotCatch;
        cf.inCatch = true;
        cf.finallyB = hasFinally ? mainFrame.finallyB : BlockId{};
        c_->tryStack.push_back(cf);
        lowerStmts(listOf(n.f[2].idx));
        c_->tryStack.pop_back();
        if (!c_->terminated) {
            if (hasFinally) {
                Place act0 = emitConst(tys_.i32(), ConstValue::make_int(0), tys_.i32(), n.line);
                emitCopyInto(mainFrame.pendingAction, act0, tys_.i32(), n.line);
            }
            emitGoto(hasFinally ? mainFrame.finallyB : afterB);
        }
    } else if (hasFinally) {
        Place act2 = emitConst(tys_.i32(), ConstValue::make_int(2), tys_.i32(), n.line);
        emitCopyInto(mainFrame.pendingAction, act2, tys_.i32(), n.line);
        emitGoto(mainFrame.finallyB);
    } else {
        emitGoto(afterB);
    }

    // ---- try normal exit ----
    c_->cur = tryExitB;
    c_->terminated = false;
    if (hasFinally) {
        Place act0 = emitConst(tys_.i32(), ConstValue::make_int(0), tys_.i32(), n.line);
        emitCopyInto(mainFrame.pendingAction, act0, tys_.i32(), n.line);
        emitGoto(mainFrame.finallyB);
    } else {
        emitGoto(afterB);
    }

    // ---- finally body ----
    if (hasFinally) {
        c_->cur = mainFrame.finallyB;
        c_->terminated = false;
        FnCtx::TryFrame ff;
        ff.inFinally = true;
        ff.pendingAction = mainFrame.pendingAction;
        c_->tryStack.push_back(ff);
        lowerStmts(listOf(n.f[3].idx));
        c_->tryStack.pop_back();
        if (!c_->terminated) {
            // pendingAction: 0=正常, 1=return（继续向外层 finally 传播）, 2=重抛
            BlockId retB = newBlock();
            BlockId rethrowB = newBlock();
            const ConstId c1 = c_->body->consts.push(ConstValue::make_int(1));
            const ConstId c2 = c_->body->consts.push(ConstValue::make_int(2));
            const uint32_t off = static_cast<uint32_t>(c_->body->switch_cases.size());
            c_->body->switch_cases.push_back({c1, retB});
            c_->body->switch_cases.push_back({c2, rethrowB});
            Terminator sw;
            sw.op = Op::SwitchInt;
            sw.place = Place::of(mainFrame.pendingAction);
            sw.cases_off = off;
            sw.cases_n = 2;
            sw.otherwise = afterB;
            setTerm(std::move(sw));

            c_->cur = retB;
            c_->terminated = false;
            emitReturnWithFinally(n.line);

            c_->cur = rethrowB;
            c_->terminated = false;
            Terminator rt;
            rt.op = Op::Throw;
            rt.place = Place{};
            setTerm(std::move(rt));
        }
    }

    c_->cur = afterB;
    c_->terminated = false;
}

void Lowerer::predeclareVar(const std::string& name, Ty ty, uint32_t line) {
    for (const auto& kv : c_->locals) {
        if (kv.first == name) {
            if (c_->body->locals[kv.second].ty != ty) {
                fail(line, "变量 '" + name + "' 在同函数内类型重复声明冲突");
            }
            return;
        }
    }
    LocalId id = newLocal(ty, true);
    bindLocal(name, id);
    c_->predecl.push_back(id);
}

void Lowerer::predeclareStmts(const std::vector<Slot>& stmts) {
    for (const Slot& st : stmts) {
        if (!isNode(st)) continue;
        const Node& n = node(st.idx);
        switch (n.kind) {
            case NodeKind::VarDeclaration:
            case NodeKind::ConstDeclaration:
            case NodeKind::ArrayDeclaration:
            case NodeKind::DictDeclaration:
                predeclareVar(strOf(n.f[0], n.line), tys_.any(), n.line);
                break;
            case NodeKind::TypedVarDeclaration:
                predeclareVar(strOf(n.f[1], n.line), tyFromName(strOf(n.f[0], n.line), n.line), n.line);
                break;
            case NodeKind::IfStatement: {
                if (isList(n.f[1])) predeclareStmts(listOf(n.f[1].idx));
                if (isList(n.f[2])) {
                    for (const Slot& es : listOf(n.f[2].idx)) {
                        if (!isNode(es)) continue;
                        const Node& en = node(es.idx);
                        if (isList(en.f[1])) predeclareStmts(listOf(en.f[1].idx));
                    }
                }
                if (isNode(n.f[3])) {
                    const Node& el = node(n.f[3].idx);
                    if (el.kind == NodeKind::ElseClause && isList(el.f[0]))
                        predeclareStmts(listOf(el.f[0].idx));
                }
                break;
            }
            case NodeKind::WhileStatement:
                if (isList(n.f[1])) predeclareStmts(listOf(n.f[1].idx));
                break;
            case NodeKind::ForStatement:
                predeclareVar(strOf(n.f[0], n.line), tys_.any(), n.line);
                if (isList(n.f[2])) predeclareStmts(listOf(n.f[2].idx));
                break;
            case NodeKind::TryStatement:
            case NodeKind::TryFinallyStatement: {
                if (isList(n.f[0])) predeclareStmts(listOf(n.f[0].idx));
                if (isStr(n.f[1]))
                    predeclareVar(ast_.strAt(n.f[1].idx), tys_.any(), n.line);
                if (isList(n.f[2])) predeclareStmts(listOf(n.f[2].idx));
                if (n.kind == NodeKind::TryFinallyStatement && isList(n.f[3]))
                    predeclareStmts(listOf(n.f[3].idx));
                break;
            }
            default:
                break;
        }
    }
}

void Lowerer::emitPreinit() {
    for (LocalId id : c_->predecl) {
        Ty ty = c_->body->locals[id].ty;
        Place v = emitConst(ty, defaultConstFor(ty), ty, 0);
        emitCopyInto(id, v, ty, 0);
    }
    // 返回值槽 l0 在入口统一初始化：try/finally 多路径汇合时 l0 所有权状态一致
    if (c_->retTy && isAnyTy(c_->retTy)) {
        Place v = emitConst(c_->retTy, ConstValue::make_none(), c_->retTy, 0);
        emitCopyInto(LocalId(0), v, c_->retTy, 0);
    }
}

void Lowerer::scanTopFuncs(const std::vector<Slot>& stmts) {
    for (const Slot& st : stmts) {
        if (!isNode(st)) continue;
        const Node& n = node(st.idx);
        if (n.kind == NodeKind::FuncDeclaration) {
            const std::string name = strOf(n.f[1], n.line);
            if (mod_.find(name).valid()) fail(n.line, "函数重复定义: " + name);
            FnSig sig;
            sig.ret = tys_.any();
            if (isList(n.f[2])) {
                for (size_t k = 0; k < listOf(n.f[2].idx).size(); ++k) sig.params.push_back(tys_.any());
            }
            FuncId fid = mod_.add_user(name, sig);
            funcNodeToId_[st.idx] = fid;
        } else if (n.kind == NodeKind::TypedFuncDeclaration) {
            const std::string retName = strOf(n.f[0], n.line);
            const std::string name = strOf(n.f[1], n.line);
            if (mod_.find(name).valid()) fail(n.line, "函数重复定义: " + name);
            FnSig sig;
            sig.ret = tyFromName(retName, n.line);
            if (!isList(n.f[2]) || !isList(n.f[3]) ||
                listOf(n.f[2].idx).size() != listOf(n.f[3].idx).size()) {
                fail(n.line, "typed 函数形参类型与形参表不匹配");
            }
            for (const Slot& ts : listOf(n.f[2].idx)) {
                sig.params.push_back(tyFromName(strOf(ts, n.line), n.line));
            }
            FuncId fid = mod_.add_user(name, sig);
            funcNodeToId_[st.idx] = fid;
        }
    }
}

void Lowerer::lowerFunction(uint32_t nodeId, FuncId fid) {
    const Node& n = node(nodeId);
    FuncDecl& fd = mod_.func(fid);
    FnCtx ctx;
    ctx.func = fid;
    ctx.body = &fd.body;
    ctx.retTy = fd.sig.ret ? fd.sig.ret : tys_.any();
    ctx.cur = Body::entry();
    ctx.terminated = false;
    c_ = &ctx;
    const bool typed = n.kind == NodeKind::TypedFuncDeclaration;
    const Slot& paramsSlot = typed ? n.f[3] : n.f[2];
    if (isList(paramsSlot)) {
        const auto& ps = listOf(paramsSlot.idx);
        for (size_t i = 0; i < ps.size(); ++i) {
            bindLocal(strOf(ps[i], n.line), LocalId(static_cast<uint32_t>(1 + i)));
        }
    }
    const Slot& bodySlot = typed ? n.f[5] : n.f[3];
    if (isList(bodySlot)) {
        predeclareStmts(listOf(bodySlot.idx));
        emitPreinit();
        lowerStmts(listOf(bodySlot.idx));
    }
    finishFunction(ctx);
    c_ = nullptr;
}

void Lowerer::finishFunction(FnCtx& ctx) {
    c_ = &ctx;
    if (!ctx.terminated) {
        const Ty rt = ctx.retTy;
        const bool isNone = rt && rt->kind == TyKind::None;
        if (!isNone) {
            Place v = emitConst(rt, defaultConstFor(rt), rt, 0);
            emitCopyInto(LocalId(0), v, rt, 0);
        }
        Terminator t;
        t.op = Op::Return;
        t.place = isNone ? Place{} : Place::of(LocalId(0));
        setTerm(std::move(t));
    }
    rebuild_preds(*ctx.body);
}

MirLowerResult Lowerer::run(uint32_t root) {
    MirLowerResult res;
    builtins_ = {
        {"output", QMIR_BI_OUTPUT},
        {"num_to_str_int", QMIR_BI_NUM_TO_STR_INT},
        {"num_to_str", QMIR_BI_NUM_TO_STR},
        {"glen", QMIR_BI_GLEN},
        {"str_to_num", QMIR_BI_STR_TO_NUM},
        {"int_to_str", QMIR_BI_INT_TO_STR},
        {"is_number", QMIR_BI_IS_NUMBER},
        {"type", QMIR_BI_TYPE},
        {"str", QMIR_BI_STR},
        {"len", QMIR_BI_LEN},
        {"int_div", QMIR_BI_INT_DIV},
        {"int_mod", QMIR_BI_INT_MOD},
        {"push", QMIR_BI_PUSH},
        {"bit_and", QMIR_BI_BIT_AND},
        {"bit_or", QMIR_BI_BIT_OR},
        {"bit_xor", QMIR_BI_BIT_XOR},
        {"bit_not", QMIR_BI_BIT_NOT},
        {"bit_shl", QMIR_BI_BIT_SHL},
        {"bit_shr", QMIR_BI_BIT_SHR},
        // 内部容器构造/下标（由字面量与下标节点发射）
        {"$arr_new", QMIR_BI_ARR_NEW},
        {"$dict_new", QMIR_BI_DICT_NEW},
        {"$index_get", QMIR_BI_INDEX_GET},
        {"$index_set", QMIR_BI_INDEX_SET},
        {"$is_number", QMIR_BI_IS_NUMBER},
        {"$iter_len", QMIR_BI_ITER_LEN},
        {"$for_keys", QMIR_BI_FOR_KEYS},
    };
    try {
        if (!isNode(ast_.nodeAt(root).f[0]) && !isList(ast_.nodeAt(root).f[0]))
            fail(0, "根节点缺少语句列表");
        Slot stmtsSlot = ast_.nodeAt(root).f[0];
        if (!isList(stmtsSlot)) fail(0, "根节点缺少语句列表");
        const std::vector<Slot>& stmts = listOf(stmtsSlot.idx);
        for (const auto& kv : builtins_) {
            FnSig sig;
            sig.ret = tys_.any();
            sig.variadic = true;
            sig.params.push_back(tys_.any());
            mod_.add_builtin(kv.second, "builtin:" + kv.first, sig);
        }
        scanTopFuncs(stmts);
        FnSig mainSig;
        mainSig.ret = tys_.none();
        FuncId mainId = mod_.add_user("<main>", mainSig);
        mod_.set_entry(mainId);
        {
            FnCtx ctx;
            ctx.func = mainId;
            ctx.body = &mod_.func(mainId).body;
            ctx.retTy = tys_.none();
            ctx.isMain = true;
            ctx.cur = Body::entry();
            ctx.terminated = false;
            c_ = &ctx;
            predeclareStmts(stmts);
            emitPreinit();
            lowerStmts(stmts);
            finishFunction(ctx);
            c_ = nullptr;
        }
        for (const Slot& st : stmts) {
            if (!isNode(st)) continue;
            const Node& n = node(st.idx);
            if (n.kind != NodeKind::FuncDeclaration && n.kind != NodeKind::TypedFuncDeclaration)
                continue;
            auto it = funcNodeToId_.find(st.idx);
            if (it != funcNodeToId_.end()) lowerFunction(st.idx, it->second);
        }
    } catch (const LowerError& e) {
        res.ok = false;
        res.error = e.msg;
        res.line = e.line;
        return res;
    }
    res.ok = true;
    return res;
}

}  // namespace

MirLowerResult lowerAstToMir(Ast& ast, uint32_t root, TyInterner& tys) {
    auto mod = std::make_unique<MirModule>(&tys);
    Lowerer lw(ast, tys, *mod);
    MirLowerResult res = lw.run(root);
    if (res.ok) res.module = std::move(mod);
    return res;
}

}  // namespace qotc
