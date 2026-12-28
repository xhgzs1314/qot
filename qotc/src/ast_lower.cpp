// AST → QOT-MIR lowering（Round 5：全局 Env / 闭包 / 类对象 / 默认与可变参 / 语法糖）。
#include "qot/ast_lower.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <deque>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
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
    struct Scope;
    struct FnCtx {
        Scope* scope = nullptr;
        FuncId func{};
        Body* body = nullptr;
        Ty retTy = nullptr;
        LocalId genvLocal{};
        LocalId cenvLocal{};
        BlockId cur{};
        bool terminated = false;
        std::vector<std::pair<BlockId, BlockId>> loops;  // (continue, break)
        struct TryFrame {
            uint32_t slot = kInvalidId;
            bool inCatch = false;
            bool inFinally = false;
            LocalId pendingAction{};
            BlockId finallyB{};
            BlockId afterB{};
        };
        std::vector<TryFrame> tryStack;
        uint32_t nextLandingSlot = 0;
    };

    struct VarPath {
        enum Kind { Unresolved = 0, OwnLocal, OwnEnv, AncestorEnv, Global };
        Kind kind = Unresolved;
        LocalId local{};
        Ty ty = nullptr;
        int envIdx = -1;
        int envDepth = 0;
    };

    struct FieldInfo {
        std::string name;
        Slot init;
        uint32_t line = 0;
    };

    struct Scope {
        Scope* parent = nullptr;
        FuncId func{};
        Ty retTy = nullptr;
        uint32_t nodeId = 0;
        bool isMain = false;
        bool isTopFunc = false;
        bool isMethod = false;
        bool isCtor = false;
        bool isLambda = false;
        bool isTypedFunc = false;
        int ctorTid = -1;
        uint32_t ctorInitNode = 0;
        std::vector<std::string> paramNames;  // 用户可见形参（方法含 this 在 0）
        std::vector<std::string> ownVars;     // 形参 + 局部变量 + 嵌套函数绑定
        std::unordered_set<std::string> ownSet;
        std::unordered_set<std::string> usedNames;
        std::unordered_set<std::string> capturedSet;
        std::vector<std::string> captured;
        std::unordered_map<std::string, int> envSlot;
        bool frameEnv = false;
        std::unordered_map<std::string, std::string> typedLocals;
        std::unordered_map<std::string, int> varClass;  // 静态类跟踪（协议方法绑定用）
        std::unordered_map<std::string, LocalId> localIds;
        std::unordered_map<std::string, Ty> localTys;
        LocalId fenvLocal{};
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
    Place emitConst(Ty ty, ConstValue cv, Ty resultTy, uint32_t line);
    // 旧管线 unifyConstPool 口径：同 double 值的 Int/Float 常量在函数体常量池里
    // 统一取“首次出现”的 kind（main 自身不重映射；函数常量池按 main→函数定义序合并）。
    struct NumEntry {
        bool isInt = true;
        int64_t i = 0;
        double f = 0.0;
    };
    std::unordered_map<uint64_t, NumEntry> numPool_;
    ConstValue sourceNumConst(bool fromInt, int64_t iv, double fv, uint32_t line);
    Place emitLoopNumAny(bool fromInt, int64_t iv, double fv, uint32_t line);
    Place emitNoneAny(uint32_t line);
    Place emitNullAny(uint32_t line);
    Place emitIntAny(int64_t v, uint32_t line);
    Place emitStrAny(const std::string& s, uint32_t line);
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
    FuncId ensureGenericBuiltin(const std::string& name);
    FuncId ensureInternalBuiltin(const std::string& name, int bi);

    // 作用域预扫描 / 捕获分析
    Scope* newScope(Scope* parent, uint32_t nodeId, bool isLambda);
    Scope* makeFuncScopeFromNode(Scope* parent, uint32_t nodeId);
    void scanStmts(Scope* sc, const std::vector<Slot>& stmts);
    void scanStmt(Scope* sc, uint32_t nodeId);
    void scanExpr(Scope* sc, uint32_t nodeId);
    void addOwnVar(Scope* sc, const std::string& name);
    void markUsed(Scope* sc, const std::string& name);
    void collectGlobalsStmts(const std::vector<Slot>& stmts);
    void addGlobal(const std::string& name);
    void scanTopLevelStmts(const std::vector<Slot>& stmts);
    void scanTopLevelStmt(uint32_t nodeId);
    void buildClass(uint32_t nodeId);
    void buildCtorScope(Scope* clsScope, int tid, uint32_t classNodeId);
    void resolveCaptures();
    void predeclareAndPreinit(Scope* sc);

    VarPath resolveVar(const std::string& name);
    Place readVarPath(const VarPath& p, Ty expected, uint32_t line);
    void assignVarValue(const std::string& name, Place val, Ty valTy, Ty expectedTy,
                        uint32_t line);
    void assignPathValue(const VarPath& p, Place val, Ty valTy, uint32_t line);
    void assignVarByName(const std::string& name, Place val, uint32_t line);
    Place closureForScope(Scope* sc, uint32_t line);
    Place envToCapture(uint32_t line);

    Place lowerExpr(uint32_t nodeId, Ty expected);
    Place lowerNullCoalesce(uint32_t nodeId, Ty expected);
    Place lowerLogicalShortCircuit(const std::string& op, uint32_t lhsNode, uint32_t rhsNode,
                                   Ty expected, uint32_t line);
    Place lowerArrayLiteral(const Slot& elems, uint32_t line);
    Place lowerDictLiteral(const Slot& entries, uint32_t line);
    std::pair<Place, Place> lowerIndexTarget(uint32_t nodeId);
    void lowerIndexAssign(uint32_t nodeId);
    Place lowerMethodCall(uint32_t callNode, bool needResult);
    Place lowerCallNode(uint32_t callNode, bool needResult);
    void lowerFieldAssign(uint32_t nodeId);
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
    bool constNumOf(uint32_t nodeId, double* out) const;
    void lowerScopeBody(Scope* sc);
    void lowerCtorScope(Scope* sc);
    void lowerLambdaScope(Scope* sc);
    void finishFunction(FnCtx& ctx);
    int builtinIdFor(const std::string& name) const;

    Ast& ast_;
    TyInterner& tys_;
    MirModule& mod_;
    FnCtx* c_ = nullptr;
    Scope* curScope_ = nullptr;
    std::deque<Scope> scopeStore_;
    std::vector<Scope*> allScopes_;
    Scope* mainScope_ = nullptr;
    std::unordered_map<uint32_t, Scope*> nodeScopes_;
    std::unordered_map<std::string, int> globalIndex_;
    std::vector<std::string> globalNames_;
    // 顶层可鉴符变量（作为全局 Env 槽：任意函数/闭包可按引用读写，读写处显式装箱/拆箱）。
    std::unordered_map<std::string, std::string> typedGlobals_;
    std::unordered_map<std::string, int> classTids_;
    std::unordered_map<std::string, int> globalClass_;
    std::vector<std::vector<FieldInfo>> classFields_;
    int classOfExpr(uint32_t nodeId, int depth = 0);
    bool classHasMethod(int tid, const std::string& name) const;
    Scope* ownerScopeOf(const std::string& name);
    void setVarClass(const std::string& name, int cls);
    std::unordered_map<std::string, int> builtins_;
    std::unordered_map<std::string, FuncId> internalBuiltins_;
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
    fail(line, "AST→MIR: 暂不支持类型 '" + raw + "'");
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

ConstValue Lowerer::sourceNumConst(bool fromInt, int64_t iv, double fv, uint32_t line) {
    (void)line;
    const double d = fromInt ? static_cast<double>(iv) : fv;
    uint64_t bits = 0;
    std::memcpy(&bits, &d, sizeof(bits));
    auto it = numPool_.find(bits);
    if (curScope_ == mainScope_) {
        // main VmCode 常量池不参与指令重映射：保留源 kind，只把首个 kind 记入统一池种子。
        if (it == numPool_.end()) {
            NumEntry e;
            e.isInt = fromInt;
            e.i = iv;
            e.f = fv;
            numPool_.emplace(bits, e);
        }
        return fromInt ? ConstValue::make_int(iv) : ConstValue::make_float(fv);
    }
    if (it != numPool_.end()) {
        return it->second.isInt ? ConstValue::make_int(it->second.i)
                                : ConstValue::make_float(it->second.f);
    }
    NumEntry e;
    e.isInt = fromInt;
    e.i = iv;
    e.f = fv;
    numPool_.emplace(bits, e);
    return fromInt ? ConstValue::make_int(iv) : ConstValue::make_float(fv);
}

Place Lowerer::emitLoopNumAny(bool fromInt, int64_t iv, double fv, uint32_t line) {
    ConstValue cv = sourceNumConst(fromInt, iv, fv, line);
    return emitConst(tys_.any(), std::move(cv), tys_.any(), line);
}

Place Lowerer::emitNoneAny(uint32_t line) {
    return emitBuiltinCall("$none_val", {}, true, line);
}

Place Lowerer::emitNullAny(uint32_t line) {
    return emitConst(tys_.any(), ConstValue::make_none(), tys_.any(), line);
}

Place Lowerer::emitIntAny(int64_t v, uint32_t line) {
    return emitConst(tys_.any(), ConstValue::make_int(v), tys_.any(), line);
}

Place Lowerer::emitStrAny(const std::string& s, uint32_t line) {
    return emitConst(tys_.any(), ConstValue::make_str(s), tys_.any(), line);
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

FuncId Lowerer::ensureGenericBuiltin(const std::string& name) {
    const std::string key = "builtin:" + name;
    FuncId fid = mod_.find(key);
    if (fid.valid()) return fid;
    FnSig sig;
    sig.ret = tys_.any();
    sig.variadic = true;
    sig.params.push_back(tys_.any());
    fid = mod_.add_builtin(QMIR_BI_BY_NAME, key, sig);
    mod_.func(fid).builtin_name_id = qotmir_builtin_id(name.c_str());
    return fid;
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

int Lowerer::builtinIdFor(const std::string& name) const {
    auto it = builtins_.find(name);
    return it == builtins_.end() ? -1 : it->second;
}

FuncId Lowerer::ensureInternalBuiltin(const std::string& name, int bi) {
    auto it = internalBuiltins_.find(name);
    if (it != internalBuiltins_.end()) return it->second;
    FnSig sig;
    sig.ret = tys_.any();
    sig.variadic = true;
    sig.params.push_back(tys_.any());
    FuncId fid = mod_.add_builtin(bi, "builtin:" + name, sig);
    internalBuiltins_[name] = fid;
    return fid;
}

// ============================================================ 作用域预扫描

Lowerer::Scope* Lowerer::newScope(Scope* parent, uint32_t nodeId, bool isLambda) {
    scopeStore_.emplace_back();
    Scope* sc = &scopeStore_.back();
    sc->parent = parent;
    sc->nodeId = nodeId;
    sc->isLambda = isLambda;
    allScopes_.push_back(sc);
    if (nodeId) nodeScopes_[nodeId] = sc;
    return sc;
}

void Lowerer::addOwnVar(Scope* sc, const std::string& name) {
    if (sc->ownSet.count(name)) return;
    sc->ownSet.insert(name);
    sc->ownVars.push_back(name);
}

void Lowerer::markUsed(Scope* sc, const std::string& name) {
    if (!sc || name.empty()) return;
    sc->usedNames.insert(name);
}

void Lowerer::scanExpr(Scope* sc, uint32_t nodeId) {
    if (!sc || !nodeId) return;
    const Node& n = node(nodeId);
    switch (n.kind) {
        case NodeKind::Literal:
            return;
        case NodeKind::Identifier:
            markUsed(sc, strOf(n.f[0], n.line));
            return;
        case NodeKind::Parenthesized:
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            return;
        case NodeKind::BinaryOp:
            if (isNode(n.f[1])) scanExpr(sc, n.f[1].idx);
            if (isNode(n.f[2])) scanExpr(sc, n.f[2].idx);
            return;
        case NodeKind::UnaryOp:
            if (isNode(n.f[1])) scanExpr(sc, n.f[1].idx);
            return;
        case NodeKind::TernaryExpr:
            for (int i = 0; i < 3; ++i)
                if (isNode(n.f[i])) scanExpr(sc, n.f[i].idx);
            return;
        case NodeKind::FunctionCall: {
            markUsed(sc, strOf(n.f[0], n.line));
            if (isList(n.f[1]))
                for (const Slot& s : listOf(n.f[1].idx))
                    if (isNode(s)) scanExpr(sc, s.idx);
            return;
        }
        case NodeKind::MethodCall: {
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            if (isList(n.f[2]))
                for (const Slot& s : listOf(n.f[2].idx))
                    if (isNode(s)) scanExpr(sc, s.idx);
            return;
        }
        case NodeKind::StaticMethodCall: {
            if (isList(n.f[2]))
                for (const Slot& s : listOf(n.f[2].idx))
                    if (isNode(s)) scanExpr(sc, s.idx);
            return;
        }
        case NodeKind::MethodCallStatement:
        case NodeKind::FunctionCallStatement:
        case NodeKind::StaticMethodCallStatement:
        case NodeKind::MacroCallStatement: {
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            return;
        }
        case NodeKind::LambdaExpr: {
            if (nodeScopes_.count(nodeId)) return;
            Scope* parent = (sc && !sc->isMain) ? sc : nullptr;
            Scope* child = makeFuncScopeFromNode(parent, nodeId);
            (void)child;
            return;
        }
        case NodeKind::FieldAccess:
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            return;
        case NodeKind::FieldAssignment:
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            if (isNode(n.f[2])) scanExpr(sc, n.f[2].idx);
            return;
        case NodeKind::Array:
        case NodeKind::Dict: {
            if (isList(n.f[0]))
                for (const Slot& s : listOf(n.f[0].idx))
                    if (isNode(s)) scanExpr(sc, s.idx);
            return;
        }
        case NodeKind::DictEntry:
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            if (isNode(n.f[1])) scanExpr(sc, n.f[1].idx);
            return;
        case NodeKind::ArrayIndex:
            markUsed(sc, strOf(n.f[0], n.line));
            if (isNode(n.f[1])) scanExpr(sc, n.f[1].idx);
            return;
        case NodeKind::ArrayIndexChain:
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            if (isNode(n.f[1])) scanExpr(sc, n.f[1].idx);
            return;
        case NodeKind::ArrayAssignment:
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            if (isNode(n.f[1])) scanExpr(sc, n.f[1].idx);
            return;
        case NodeKind::FunctionRef:
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            if (isList(n.f[1]))
                for (const Slot& s : listOf(n.f[1].idx))
                    if (isNode(s)) scanExpr(sc, s.idx);
            return;
        default:
            return;
    }
}

void Lowerer::scanStmts(Scope* sc, const std::vector<Slot>& stmts) {
    for (const Slot& st : stmts)
        if (isNode(st)) scanStmt(sc, st.idx);
}

void Lowerer::scanStmt(Scope* sc, uint32_t nodeId) {
    const Node& n = node(nodeId);
    switch (n.kind) {
        case NodeKind::Annotation:
            return;
        case NodeKind::VarDeclaration:
        case NodeKind::ConstDeclaration:
        case NodeKind::ArrayDeclaration:
        case NodeKind::DictDeclaration: {
            addOwnVar(sc, strOf(n.f[0], n.line));
            if (n.kind == NodeKind::VarDeclaration || n.kind == NodeKind::ConstDeclaration) {
                if (isNode(n.f[1])) scanExpr(sc, n.f[1].idx);
            } else if (isList(n.f[1])) {
                for (const Slot& s : listOf(n.f[1].idx))
                    if (isNode(s)) scanExpr(sc, s.idx);
            }
            return;
        }
        case NodeKind::TypedVarDeclaration: {
            const std::string name = strOf(n.f[1], n.line);
            addOwnVar(sc, name);
            sc->typedLocals[name] = strOf(n.f[0], n.line);
            if (isNode(n.f[2])) scanExpr(sc, n.f[2].idx);
            return;
        }
        case NodeKind::Assignment:
            markUsed(sc, strOf(n.f[0], n.line));
            if (isNode(n.f[1])) scanExpr(sc, n.f[1].idx);
            return;
        case NodeKind::FunctionCallStatement:
        case NodeKind::MethodCallStatement:
        case NodeKind::StaticMethodCallStatement:
        case NodeKind::MacroCallStatement:
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            return;
        case NodeKind::ArrayAssignment:
            scanExpr(sc, nodeId);
            return;
        case NodeKind::ReturnStatement:
        case NodeKind::ThrowStatement:
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            return;
        case NodeKind::IfStatement: {
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            if (isList(n.f[1])) scanStmts(sc, listOf(n.f[1].idx));
            if (isList(n.f[2])) {
                for (const Slot& es : listOf(n.f[2].idx)) {
                    if (!isNode(es)) continue;
                    const Node& en = node(es.idx);
                    if (isNode(en.f[0])) scanExpr(sc, en.f[0].idx);
                    if (isList(en.f[1])) scanStmts(sc, listOf(en.f[1].idx));
                }
            }
            if (isNode(n.f[3])) {
                const Node& el = node(n.f[3].idx);
                if (el.kind == NodeKind::ElseClause && isList(el.f[0]))
                    scanStmts(sc, listOf(el.f[0].idx));
            }
            return;
        }
        case NodeKind::WhileStatement:
            if (isNode(n.f[0])) scanExpr(sc, n.f[0].idx);
            if (isList(n.f[1])) scanStmts(sc, listOf(n.f[1].idx));
            return;
        case NodeKind::ForStatement: {
            addOwnVar(sc, strOf(n.f[0], n.line));
            if (isNode(n.f[1])) scanExpr(sc, n.f[1].idx);
            if (isList(n.f[2])) scanStmts(sc, listOf(n.f[2].idx));
            return;
        }
        case NodeKind::TryStatement:
        case NodeKind::TryFinallyStatement: {
            if (isList(n.f[0])) scanStmts(sc, listOf(n.f[0].idx));
            if (isStr(n.f[1])) addOwnVar(sc, ast_.strAt(n.f[1].idx));
            if (isList(n.f[2])) scanStmts(sc, listOf(n.f[2].idx));
            if (n.kind == NodeKind::TryFinallyStatement && isList(n.f[3]))
                scanStmts(sc, listOf(n.f[3].idx));
            return;
        }
        case NodeKind::FuncDeclaration:
        case NodeKind::TypedFuncDeclaration: {
            const std::string fname = strOf(n.f[1], n.line);
            if (n.kind == NodeKind::FuncDeclaration) addOwnVar(sc, fname);
            if (!nodeScopes_.count(nodeId)) makeFuncScopeFromNode(sc, nodeId);
            return;
        }
        case NodeKind::ClassDeclaration:
            return;  // 仅顶层类（顶层在 scanTopLevelStmt 处理）
        default:
            return;
    }
}

void Lowerer::collectGlobalsStmts(const std::vector<Slot>& stmts) {
    for (const Slot& st : stmts) {
        if (!isNode(st)) continue;
        const Node& n = node(st.idx);
        switch (n.kind) {
            case NodeKind::VarDeclaration:
            case NodeKind::ConstDeclaration:
            case NodeKind::ArrayDeclaration:
            case NodeKind::DictDeclaration:
                addGlobal(strOf(n.f[0], n.line));
                break;
            case NodeKind::TypedVarDeclaration: {
                const std::string nm = strOf(n.f[1], n.line);
                addGlobal(nm);
                typedGlobals_[nm] = strOf(n.f[0], n.line);
                break;
            }
            case NodeKind::ForStatement:
                addGlobal(strOf(n.f[0], n.line));
                if (isList(n.f[2])) collectGlobalsStmts(listOf(n.f[2].idx));
                break;
            case NodeKind::IfStatement:
                if (isList(n.f[1])) collectGlobalsStmts(listOf(n.f[1].idx));
                if (isList(n.f[2])) {
                    for (const Slot& es : listOf(n.f[2].idx)) {
                        if (!isNode(es)) continue;
                        const Node& en = node(es.idx);
                        if (isList(en.f[1])) collectGlobalsStmts(listOf(en.f[1].idx));
                    }
                }
                if (isNode(n.f[3])) {
                    const Node& el = node(n.f[3].idx);
                    if (el.kind == NodeKind::ElseClause && isList(el.f[0]))
                        collectGlobalsStmts(listOf(el.f[0].idx));
                }
                break;
            case NodeKind::WhileStatement:
                if (isList(n.f[1])) collectGlobalsStmts(listOf(n.f[1].idx));
                break;
            case NodeKind::TryStatement:
            case NodeKind::TryFinallyStatement:
                if (isList(n.f[0])) collectGlobalsStmts(listOf(n.f[0].idx));
                if (isStr(n.f[1])) addGlobal(ast_.strAt(n.f[1].idx));
                if (isList(n.f[2])) collectGlobalsStmts(listOf(n.f[2].idx));
                if (n.kind == NodeKind::TryFinallyStatement && isList(n.f[3]))
                    collectGlobalsStmts(listOf(n.f[3].idx));
                break;
            default:
                break;
        }
    }
}

void Lowerer::addGlobal(const std::string& name) {
    if (globalIndex_.count(name)) return;
    int idx = static_cast<int>(globalNames_.size());
    globalIndex_[name] = idx;
    globalNames_.push_back(name);
}

Lowerer::Scope* Lowerer::makeFuncScopeFromNode(Scope* parent, uint32_t nodeId) {
    const Node& n = node(nodeId);
    std::vector<std::string> paramNames;
    bool isLambda = n.kind == NodeKind::LambdaExpr;
    bool isTyped = n.kind == NodeKind::TypedFuncDeclaration;
    enum Kind { F_FUNC, F_TYPED, F_LAMBDA } kind = isLambda ? F_LAMBDA
                                                 : (isTyped ? F_TYPED : F_FUNC);
    std::vector<std::string> paramTypeNames;
    std::string fname;
    uint32_t bodyNode = 0;
    uint32_t line = n.line;
    if (kind == F_FUNC) {
        fname = strOf(n.f[1], n.line);
        if (isList(n.f[2]))
            for (const Slot& p : listOf(n.f[2].idx)) paramNames.push_back(strOf(p, n.line));
    } else if (kind == F_TYPED) {
        fname = strOf(n.f[1], n.line);
        if (isList(n.f[2]))
            for (const Slot& p : listOf(n.f[2].idx)) paramTypeNames.push_back(strOf(p, n.line));
        if (isList(n.f[3]))
            for (const Slot& p : listOf(n.f[3].idx)) paramNames.push_back(strOf(p, n.line));
    } else {
        fname = "<lambda_" + std::to_string(nodeId) + ">";
        if (isList(n.f[0]))
            for (const Slot& p : listOf(n.f[0].idx)) paramNames.push_back(strOf(p, n.line));
    }
    Scope* sc = newScope(parent, nodeId, isLambda);
    sc->isLambda = isLambda;
    sc->isTypedFunc = isTyped;
    if (kind == F_FUNC && parent == nullptr) sc->isTopFunc = true;
    sc->paramNames = paramNames;

    FnSig sig;
    sig.ret = tys_.any();
    if (kind == F_TYPED) {
        const std::string rt = strOf(n.f[0], n.line);
        sig.ret = tyFromName(rt, line);
        if (paramTypeNames.size() != paramNames.size())
            fail(line, "typed 函数形参类型与形参表不匹配");
        for (const std::string& tn : paramTypeNames)
            sig.params.push_back(tyFromName(tn, line));
        for (size_t i = 0; i < paramNames.size() && i < paramTypeNames.size(); ++i)
            sc->typedLocals[paramNames[i]] = paramTypeNames[i];
    } else {
        for (size_t i = 0; i < paramNames.size(); ++i) sig.params.push_back(tys_.any());
    }
    const uint32_t nUser = static_cast<uint32_t>(sig.params.size());
    sig.params.push_back(tys_.any());  // hidden genv
    sig.params.push_back(tys_.any());  // hidden cenv
    FuncId fid = mod_.add_user(fname, sig);
    sc->func = fid;
    sc->retTy = sig.ret;
    FuncDecl& fd = mod_.func(fid);
    fd.user_params = nUser;
    if (kind == F_FUNC) {
        Slot s4 = ast_.shadow(nodeId, 4);
        Slot s5 = ast_.shadow(nodeId, 5);
        if (s5.tag == Slot::Tag::Int) {
            fd.param_required = static_cast<int32_t>(s5.ival);
            fd.param_rest_idx = (s4.tag == Slot::Tag::Int) ? static_cast<int32_t>(s4.ival) : -1;
        }
    }
    // seed own vars: params
    for (const std::string& pn : paramNames) addOwnVar(sc, pn);
    if (kind == F_TYPED) {
        const Slot& bodySlot = n.f[5];
        if (isList(bodySlot)) scanStmts(sc, listOf(bodySlot.idx));
    } else if (kind == F_FUNC) {
        const Slot& bodySlot = n.f[3];
        if (isList(bodySlot)) scanStmts(sc, listOf(bodySlot.idx));
    } else {
        if (isNode(n.f[1])) scanExpr(sc, n.f[1].idx);
    }
    (void)bodyNode;
    return sc;
}

void Lowerer::buildClass(uint32_t nodeId) {
    const Node& n = node(nodeId);
    const std::string cname = strOf(n.f[0], n.line);
    if (classTids_.count(cname)) fail(n.line, "类 '" + cname + "' 重复声明");
    const int tid = static_cast<int>(mod_.classes.size());
    ClassMeta cm;
    cm.name = cname;
    classTids_[cname] = tid;
    std::vector<Slot> members;
    if (isList(n.f[1])) members = listOf(n.f[1].idx);
    // 字段
    std::vector<FieldInfo> fields;
    for (const Slot& ms : members) {
        if (!isNode(ms)) continue;
        const Node& m = node(ms.idx);
        if (m.kind != NodeKind::Field) continue;
        FieldInfo fi;
        fi.name = strOf(m.f[0], m.line);
        fi.init = m.f[1];
        fi.line = m.line;
        for (const FieldInfo& prev : fields)
            if (prev.name == fi.name) fail(m.line, "类 '" + cname + "' 字段重复: " + fi.name);
        mod_.intern_field(fi.name);
        cm.fields.push_back(fi.name);
        fields.push_back(fi);
    }
    // 方法扫描（先建 init/ctor 及普通方法 scope）
    uint32_t initNode = 0;
    std::vector<std::pair<std::string, uint32_t>> methodNodes;
    for (const Slot& ms : members) {
        if (!isNode(ms)) continue;
        const Node& m = node(ms.idx);
        if (m.kind != NodeKind::Method) continue;
        const std::string mname = strOf(m.f[1], m.line);
        if (mname == "init") {
            initNode = ms.idx;
        } else {
            methodNodes.emplace_back(mname, ms.idx);
        }
    }
    // 注册 ClassMeta 占位（ctor/method 随后填）
    mod_.classes.push_back(cm);
    // 普通方法
    for (const auto& mn : methodNodes) {
        const uint32_t mNodeId = mn.second;
        const Node& m = node(mNodeId);
        std::vector<std::string> declared;
        if (isList(m.f[2]))
            for (const Slot& p : listOf(m.f[2].idx)) declared.push_back(strOf(p, m.line));
        Scope* sc = newScope(nullptr, mNodeId, false);
        sc->isMethod = true;
        sc->paramNames.push_back("this");
        for (const std::string& p : declared) sc->paramNames.push_back(p);
        FnSig sig;
        sig.ret = tys_.any();
        for (size_t i = 0; i < sc->paramNames.size(); ++i) sig.params.push_back(tys_.any());
        const uint32_t nUser = static_cast<uint32_t>(sig.params.size());
        sig.params.push_back(tys_.any());
        sig.params.push_back(tys_.any());
        const std::string mangled = cname + "::" + mn.first;
        FuncId fid = mod_.add_user(mangled, sig);
        sc->func = fid;
        sc->retTy = tys_.any();
        FuncDecl& fd = mod_.func(fid);
        fd.user_params = nUser;
        Slot s4 = ast_.shadow(mNodeId, 4);
        Slot s5 = ast_.shadow(mNodeId, 5);
        if (s5.tag == Slot::Tag::Int) {
            fd.param_required = 1 + static_cast<int32_t>(s5.ival);
            fd.param_rest_idx = (s4.tag == Slot::Tag::Int && s4.ival >= 0)
                                    ? 1 + static_cast<int32_t>(s4.ival) : -1;
        }
        mod_.intern_method(mn.first);
        for (const std::string& p : sc->paramNames) addOwnVar(sc, p);
        if (isList(m.f[3])) scanStmts(sc, listOf(m.f[3].idx));
        mod_.classes[static_cast<size_t>(tid)].methods.emplace_back(mn.first, fid);
    }
    // 构造器（init 方法或空构造）
    Scope* ctorScope = newScope(nullptr, nodeId, false);
    ctorScope->isCtor = true;
    ctorScope->ctorTid = tid;
    ctorScope->ctorInitNode = initNode;
    std::vector<std::string> initParams;
    if (initNode) {
        const Node& m = node(initNode);
        if (isList(m.f[2]))
            for (const Slot& p : listOf(m.f[2].idx)) initParams.push_back(strOf(p, m.line));
    }
    ctorScope->paramNames = initParams;
    addOwnVar(ctorScope, "this");
    for (const std::string& p : initParams) addOwnVar(ctorScope, p);
    FnSig csig;
    csig.ret = tys_.any();
    for (size_t i = 0; i < initParams.size(); ++i) csig.params.push_back(tys_.any());
    const uint32_t cUser = static_cast<uint32_t>(csig.params.size());
    csig.params.push_back(tys_.any());
    csig.params.push_back(tys_.any());
    FuncId ctorFid = mod_.add_user(cname, csig);
    ctorScope->func = ctorFid;
    ctorScope->retTy = tys_.any();
    FuncDecl& cfd = mod_.func(ctorFid);
    cfd.user_params = cUser;
    if (initNode) {
        Slot s4 = ast_.shadow(initNode, 4);
        Slot s5 = ast_.shadow(initNode, 5);
        if (s5.tag == Slot::Tag::Int) {
            cfd.param_required = static_cast<int32_t>(s5.ival);
            cfd.param_rest_idx = (s4.tag == Slot::Tag::Int && s4.ival >= 0)
                                     ? static_cast<int32_t>(s4.ival) : -1;
        }
        const Node& m = node(initNode);
        if (isList(m.f[3])) scanStmts(ctorScope, listOf(m.f[3].idx));
    }
    mod_.classes[static_cast<size_t>(tid)].ctor = ctorFid;
    classFields_.push_back(fields);
    // classFields_ 顺序需与 tid 对齐：buildClass 按声明序调用，push 对齐
}

void Lowerer::scanTopLevelStmt(uint32_t nodeId) {
    const Node& n = node(nodeId);
    switch (n.kind) {
        case NodeKind::VarDeclaration:
        case NodeKind::ConstDeclaration:
        case NodeKind::ArrayDeclaration:
        case NodeKind::DictDeclaration: {
            // 顶层动态变量是全局槽，不加入 mainScope ownVars
            if (n.kind == NodeKind::VarDeclaration || n.kind == NodeKind::ConstDeclaration) {
                if (isNode(n.f[1])) scanExpr(mainScope_, n.f[1].idx);
            } else if (isList(n.f[1])) {
                const uint32_t listId = n.f[1].idx;
                for (const Slot& s : listOf(listId))
                    if (isNode(s)) scanExpr(mainScope_, s.idx);
            }
            return;
        }
        case NodeKind::TypedVarDeclaration: {
            // 顶层可鉴符变量走全局 Env 槽（不加入 mainScope 局部槽）。
            if (isNode(n.f[2])) scanExpr(mainScope_, n.f[2].idx);
            return;
        }
        case NodeKind::FuncDeclaration:
        case NodeKind::TypedFuncDeclaration: {
            if (!nodeScopes_.count(nodeId)) {
                Scope* sc = makeFuncScopeFromNode(nullptr, nodeId);
                sc->isTopFunc = true;
            }
            return;
        }
        case NodeKind::ClassDeclaration:
            if (!classTids_.count(strOf(n.f[0], n.line))) buildClass(nodeId);
            return;
        default:
            break;
    }
    // 顶层控制流：作用域仍是 mainScope（动态顶层变量按全局名解析）
    switch (n.kind) {
        case NodeKind::IfStatement: {
            if (isNode(n.f[0])) scanExpr(mainScope_, n.f[0].idx);
            auto scanBlock = [&](const Slot& listSlot) {
                if (!isList(listSlot)) return;
                for (const Slot& s : listOf(listSlot.idx))
                    if (isNode(s)) scanTopLevelStmt(s.idx);
            };
            scanBlock(n.f[1]);
            if (isList(n.f[2])) {
                for (const Slot& es : listOf(n.f[2].idx)) {
                    if (!isNode(es)) continue;
                    const Node& en = node(es.idx);
                    if (isNode(en.f[0])) scanExpr(mainScope_, en.f[0].idx);
                    scanBlock(en.f[1]);
                }
            }
            if (isNode(n.f[3])) {
                const Node& el = node(n.f[3].idx);
                if (el.kind == NodeKind::ElseClause) scanBlock(el.f[0]);
            }
            return;
        }
        case NodeKind::WhileStatement:
            if (isNode(n.f[0])) scanExpr(mainScope_, n.f[0].idx);
            if (isList(n.f[1]))
                for (const Slot& s : listOf(n.f[1].idx))
                    if (isNode(s)) scanTopLevelStmt(s.idx);
            return;
        case NodeKind::ForStatement:
            if (isNode(n.f[1])) scanExpr(mainScope_, n.f[1].idx);
            if (isList(n.f[2]))
                for (const Slot& s : listOf(n.f[2].idx))
                    if (isNode(s)) scanTopLevelStmt(s.idx);
            return;
        case NodeKind::TryStatement:
        case NodeKind::TryFinallyStatement:
            if (isList(n.f[0]))
                for (const Slot& s : listOf(n.f[0].idx))
                    if (isNode(s)) scanTopLevelStmt(s.idx);
            if (isList(n.f[2]))
                for (const Slot& s : listOf(n.f[2].idx))
                    if (isNode(s)) scanTopLevelStmt(s.idx);
            if (n.kind == NodeKind::TryFinallyStatement && isList(n.f[3]))
                for (const Slot& s : listOf(n.f[3].idx))
                    if (isNode(s)) scanTopLevelStmt(s.idx);
            return;
        case NodeKind::Annotation:
            return;
        default:
            scanStmt(mainScope_, nodeId);
            return;
    }
}

void Lowerer::resolveCaptures() {
    for (Scope* sc : allScopes_) {
        if (sc->isMain) continue;
        for (const std::string& name : sc->usedNames) {
            if (sc->ownSet.count(name)) continue;
            for (Scope* a = sc->parent; a; a = a->parent) {
                if (a->ownSet.count(name)) {
                    a->capturedSet.insert(name);
                    break;
                }
            }
        }
    }
    for (Scope* sc : allScopes_) {
        int idx = 0;
        for (const std::string& name : sc->ownVars) {
            if (sc->capturedSet.count(name)) {
                sc->envSlot[name] = idx++;
                sc->captured.push_back(name);
            }
        }
        sc->frameEnv = idx > 0;
    }
}

// ============================================================ 变量解析

Lowerer::VarPath Lowerer::resolveVar(const std::string& name) {
    VarPath p;
    Scope* s = curScope_;
    if (!s) return p;
    if (s->ownSet.count(name)) {
        auto es = s->envSlot.find(name);
        if (es != s->envSlot.end()) {
            p.kind = VarPath::OwnEnv;
            p.envIdx = es->second;
            auto ti = s->typedLocals.find(name);
            p.ty = (ti != s->typedLocals.end()) ? tyFromName(ti->second, 0) : tys_.any();
            return p;
        }
        auto li = s->localIds.find(name);
        if (li != s->localIds.end()) {
            p.kind = VarPath::OwnLocal;
            p.local = li->second;
            auto ti = s->localTys.find(name);
            p.ty = (ti != s->localTys.end()) ? ti->second : tys_.any();
            return p;
        }
        return p;
    }
    int depth = 0;
    for (Scope* a = s->parent; a; a = a->parent) {
        if (a->ownSet.count(name)) {
            auto es = a->envSlot.find(name);
            if (es != a->envSlot.end()) {
                p.kind = VarPath::AncestorEnv;
                p.envIdx = es->second;
                p.envDepth = depth;
                auto ti = a->typedLocals.find(name);
                p.ty = (ti != a->typedLocals.end()) ? tyFromName(ti->second, 0) : tys_.any();
            }
            return p;
        }
        if (a->frameEnv) ++depth;
    }
    auto gi = globalIndex_.find(name);
    if (gi != globalIndex_.end()) {
        p.kind = VarPath::Global;
        p.envIdx = gi->second;
        auto tg = typedGlobals_.find(name);
        p.ty = (tg != typedGlobals_.end()) ? tyFromName(tg->second, 0) : tys_.any();
        return p;
    }
    return p;
}

Place Lowerer::readVarPath(const VarPath& p, Ty expected, uint32_t line) {
    Place out;
    switch (p.kind) {
        case VarPath::OwnLocal: {
            if (p.ty->kind == TyKind::Any || p.ty->kind == TyKind::Top) {
                LocalId tmp = newLocal(p.ty);
                emitCopyInto(tmp, Place::of(p.local), p.ty, line);
                out = Place::of(tmp);
            } else {
                LocalId tmp = newLocal(p.ty);
                emitCopyInto(tmp, Place::of(p.local), p.ty, line);
                out = Place::of(tmp);
            }
            break;
        }
        case VarPath::OwnEnv:
            out = emitBuiltinCall("$env_get",
                                  {Place::of(c_->scope->fenvLocal), emitIntAny(p.envIdx, line)},
                                  true, line);
            if (p.ty && !isAnyTy(p.ty)) out = coerce(out, tys_.any(), p.ty, line);
            break;
        case VarPath::AncestorEnv:
            out = emitBuiltinCall(
                "$env_up_get",
                {Place::of(c_->cenvLocal), emitIntAny(p.envDepth, line),
                 emitIntAny(p.envIdx, line)},
                true, line);
            if (p.ty && !isAnyTy(p.ty)) out = coerce(out, tys_.any(), p.ty, line);
            break;
        case VarPath::Global:
            out = emitBuiltinCall("$env_get",
                                  {Place::of(c_->genvLocal), emitIntAny(p.envIdx, line)}, true,
                                  line);
            if (p.ty && !isAnyTy(p.ty)) out = coerce(out, tys_.any(), p.ty, line);
            break;
        default:
            fail(line, "AST→MIR: 未定义变量");
    }
    if (expected && !isAnyTy(expected)) {
        if (isAnyTy(p.ty)) return coerce(out, tys_.any(), expected, line);
        if (p.ty != expected) return coerce(out, p.ty, expected, line);
    }
    return out;
}

void Lowerer::assignPathValue(const VarPath& p, Place val, Ty valTy, uint32_t line) {
    switch (p.kind) {
        case VarPath::OwnLocal: {
            Ty ty = p.ty ? p.ty : tys_.any();
            Place v = coerce(val, valTy, ty, line);
            emitCopyInto(p.local, v, ty, line);
            return;
        }
        case VarPath::OwnEnv: {
            Place v = coerce(val, valTy, tys_.any(), line);
            if (p.ty && !isAnyTy(p.ty)) {
                Place t = coerce(val, valTy, p.ty, line);
                v = coerce(t, p.ty, tys_.any(), line);
            }
            emitBuiltinCall("$env_set",
                            {Place::of(c_->scope->fenvLocal), emitIntAny(p.envIdx, line), v},
                            false, line);
            return;
        }
        case VarPath::AncestorEnv: {
            Place v = coerce(val, valTy, tys_.any(), line);
            if (p.ty && !isAnyTy(p.ty)) {
                Place t = coerce(val, valTy, p.ty, line);
                v = coerce(t, p.ty, tys_.any(), line);
            }
            emitBuiltinCall("$env_up_set",
                            {Place::of(c_->cenvLocal), emitIntAny(p.envDepth, line),
                             emitIntAny(p.envIdx, line), v},
                            false, line);
            return;
        }
        case VarPath::Global: {
            Place v = coerce(val, valTy, tys_.any(), line);
            if (p.ty && !isAnyTy(p.ty)) {
                Place t = coerce(val, valTy, p.ty, line);
                v = coerce(t, p.ty, tys_.any(), line);
            }
            emitBuiltinCall("$env_set",
                            {Place::of(c_->genvLocal), emitIntAny(p.envIdx, line), v}, false,
                            line);
            return;
        }
        default:
            fail(line, "AST→MIR: 未定义变量赋值");
    }
}

void Lowerer::assignVarByName(const std::string& name, Place val, uint32_t line) {
    VarPath p = resolveVar(name);
    if (p.kind == VarPath::Unresolved) {
        // 未声明变量赋值：保持旧管线的宽松行为（求值副作用已发生，忽略存储）
        return;
    }
    assignPathValue(p, val, placeTypeOf(val), line);
}

void Lowerer::assignVarValue(const std::string& name, Place val, Ty valTy, Ty expectedTy,
                             uint32_t line) {
    (void)expectedTy;
    VarPath p = resolveVar(name);
    if (p.kind == VarPath::Unresolved) return;
    assignPathValue(p, val, valTy, line);
}

// ============================================================ 预声明与预初始化

void Lowerer::predeclareAndPreinit(Scope* sc) {
    FnCtx* saved = c_;
    (void)saved;
    // 1) 为未捕获的 own var 创建 MIR 局部槽（参数已有局部槽）
    for (const std::string& name : sc->ownVars) {
        if (sc->paramNames.size() && std::find(sc->paramNames.begin(), sc->paramNames.end(), name) !=
                                         sc->paramNames.end())
            continue;
        if (sc->envSlot.count(name)) continue;
        if (sc->localIds.count(name)) continue;
        Ty ty = tys_.any();
        auto tit = sc->typedLocals.find(name);
        if (tit != sc->typedLocals.end()) ty = tyFromName(tit->second, 0);
        LocalId id = newLocal(ty, true);
        sc->localIds[name] = id;
        sc->localTys[name] = ty;
    }
    // 2) 预初始化默认值（参数/this 除外；捕获槽写入动态 null 或 typed 默认值装箱）
    for (const std::string& name : sc->ownVars) {
        if (std::find(sc->paramNames.begin(), sc->paramNames.end(), name) != sc->paramNames.end())
            continue;
        auto es = sc->envSlot.find(name);
        if (es != sc->envSlot.end()) {
            Place initV = emitNullAny(0);
            auto tit = sc->typedLocals.find(name);
            if (tit != sc->typedLocals.end()) {
                Ty t = tyFromName(tit->second, 0);
                Place dv = emitConst(t, defaultConstFor(t), t, 0);
                initV = coerce(dv, t, tys_.any(), 0);
            }
            emitBuiltinCall("$env_set",
                            {Place::of(sc->fenvLocal), emitIntAny(es->second, 0), initV},
                            false, 0);
            continue;
        }
        auto li = sc->localIds.find(name);
        if (li == sc->localIds.end()) continue;
        Ty ty = sc->localTys[name];
        Place v = (ty && (ty->kind == TyKind::Any || ty->kind == TyKind::Top))
                      ? emitConst(ty, ConstValue::make_none(), ty, 0)
                      : emitConst(ty, defaultConstFor(ty), ty, 0);
        emitCopyInto(li->second, v, ty, 0);
    }
}

// ============================================================ 闭包/环境辅助

Place Lowerer::envToCapture(uint32_t line) {
    Scope* sc = curScope_;
    if (!sc || sc->isMain) return emitNullAny(line);
    if (sc->frameEnv && sc->fenvLocal.valid()) {
        LocalId tmp = newLocal(tys_.any());
        emitCopyInto(tmp, Place::of(sc->fenvLocal), tys_.any(), line);
        return Place::of(tmp);
    }
    LocalId tmp = newLocal(tys_.any());
    emitCopyInto(tmp, Place::of(c_->cenvLocal), tys_.any(), line);
    return Place::of(tmp);
}

Place Lowerer::closureForScope(Scope* sc, uint32_t line) {
    std::vector<Place> args;
    args.push_back(emitIntAny(static_cast<int64_t>(sc->func.value), line));
    args.push_back(envToCapture(line));
    return emitBuiltinCall("$closure_new", args, true, line);
}

bool Lowerer::classHasMethod(int tid, const std::string& name) const {
    if (tid < 0 || static_cast<size_t>(tid) >= mod_.classes.size()) return false;
    for (const auto& mn : mod_.classes[static_cast<size_t>(tid)].methods)
        if (mn.first == name) return true;
    return false;
}

Lowerer::Scope* Lowerer::ownerScopeOf(const std::string& name) {
    for (Scope* s = curScope_; s; s = s->parent)
        if (s->ownSet.count(name)) return s;
    return nullptr;
}

void Lowerer::setVarClass(const std::string& name, int cls) {
    VarPath p = resolveVar(name);
    if (p.kind == VarPath::Unresolved) return;
    if (p.kind == VarPath::Global) {
        globalClass_[name] = cls;
        return;
    }
    Scope* o = ownerScopeOf(name);
    if (o) o->varClass[name] = cls;
}

int Lowerer::classOfExpr(uint32_t nodeId, int depth) {
    if (!nodeId || depth > 24) return -1;
    const Node& n = node(nodeId);
    switch (n.kind) {
        case NodeKind::Parenthesized:
            return isNode(n.f[0]) ? classOfExpr(n.f[0].idx, depth + 1) : -1;
        case NodeKind::Identifier: {
            const std::string name = strOf(n.f[0], n.line);
            VarPath p = resolveVar(name);
            if (p.kind == VarPath::Unresolved) return -1;
            if (p.kind == VarPath::Global) {
                auto it = globalClass_.find(name);
                return it == globalClass_.end() ? -1 : it->second;
            }
            Scope* o = ownerScopeOf(name);
            if (!o) return -1;
            auto it = o->varClass.find(name);
            return it == o->varClass.end() ? -1 : it->second;
        }
        case NodeKind::FunctionCall: {
            const std::string name = strOf(n.f[0], n.line);
            auto it = classTids_.find(name);
            return it == classTids_.end() ? -1 : it->second;
        }
        case NodeKind::BinaryOp: {
            const std::string op = strOf(n.f[0], n.line);
            const char* mid = nullptr;
            if (op == "+") mid = "__add__";
            else if (op == "-") mid = "__sub__";
            else if (op == "*") mid = "__mul__";
            else if (op == "/") mid = "__div__";
            else if (op == "%") mid = "__mod__";
            if (!mid) return -1;
            // 静态绑定后返回类型按协议惯例 = 接收者类（算术链继续绑定）。
            int lc = isNode(n.f[1]) ? classOfExpr(n.f[1].idx, depth + 1) : -1;
            if (lc >= 0 && classHasMethod(lc, mid)) return lc;
            int rc = isNode(n.f[2]) ? classOfExpr(n.f[2].idx, depth + 1) : -1;
            if (rc >= 0 && classHasMethod(rc, mid)) return rc;
            return -1;
        }
        case NodeKind::MethodCall: {
            const std::string mname = strOf(n.f[1], n.line);
            if (mname == "__add__" || mname == "__sub__" || mname == "__mul__" ||
                mname == "__div__" || mname == "__mod__") {
                int c = isNode(n.f[0]) ? classOfExpr(n.f[0].idx, depth + 1) : -1;
                if (c >= 0 && classHasMethod(c, mname)) return c;
            }
            return -1;
        }
        case NodeKind::TernaryExpr: {
            int a = isNode(n.f[1]) ? classOfExpr(n.f[1].idx, depth + 1) : -1;
            int b = isNode(n.f[2]) ? classOfExpr(n.f[2].idx, depth + 1) : -1;
            return (a >= 0 && a == b) ? a : -1;
        }
        default:
            return -1;
    }
}

// ============================================================ 表达式 lowering

bool Lowerer::constNumOf(uint32_t nodeId, double* out) const {
    const Node& n = node(nodeId);
    if (n.kind == NodeKind::Literal) {
        const Slot& v = n.f[0];
        if (v.tag == Slot::Tag::Int) {
            *out = static_cast<double>(v.ival);
            return true;
        }
        if (v.tag == Slot::Tag::Float) {
            *out = v.fval;
            return true;
        }
        if (v.tag == Slot::Tag::BigInt) {
            *out = std::strtod(ast_.strAt(v.idx).c_str(), nullptr);
            return true;
        }
        return false;
    }
    if (n.kind == NodeKind::UnaryOp && isStr(n.f[0]) &&
        (ast_.strAt(n.f[0].idx) == "-" || ast_.strAt(n.f[0].idx) == "UMINUS")) {
        double v = 0;
        if (constNumOf(nodeIdOf(n.f[1], n.line), &v)) {
            *out = -v;
            return true;
        }
    }
    if (n.kind == NodeKind::Parenthesized) return constNumOf(nodeIdOf(n.f[0], n.line), out);
    return false;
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
        const std::string baseName = strOf(n.f[0], n.line);
        VarPath vp = resolveVar(baseName);
        Place b;
        if (vp.kind != VarPath::Unresolved) {
            b = readVarPath(vp, nullptr, n.line);
        } else {
            b = emitNoneAny(n.line);
        }
        b = coerce(b, placeTypeOf(b), tys_.any(), n.line);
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

Place Lowerer::lowerNullCoalesce(uint32_t nodeId, Ty expected) {
    const Node& n = node(nodeId);
    const uint32_t lhsNode = nodeIdOf(n.f[1], n.line);
    const uint32_t rhsNode = nodeIdOf(n.f[2], n.line);
    Ty resTy = (expected && !isAnyTy(expected)) ? expected : tys_.any();
    Place lhsP = lowerExpr(lhsNode, nullptr);
    lhsP = coerce(lhsP, placeTypeOf(lhsP), tys_.any(), n.line);
    Place nullP = emitNullAny(n.line);
    Place eqDyn = emitBinTemp(MB_EQ, lhsP, nullP, tys_.any(), n.line);
    Place isNullB = emitCast(eqDyn, tys_.any(), tys_.bool_(), MC_ANY_TO_BOOL, n.line);
    BlockId rhsB = newBlock();
    BlockId useLhsB = newBlock();
    BlockId mergeB = newBlock();
    emitCondBranch(isNullB, rhsB, useLhsB, n.line);
    LocalId res = newLocal(resTy);
    c_->cur = useLhsB;
    c_->terminated = false;
    {
        Place v = coerce(lhsP, tys_.any(), resTy, n.line);
        emitCopyInto(res, v, resTy, n.line);
        emitGoto(mergeB);
    }
    c_->cur = rhsB;
    c_->terminated = false;
    {
        Place rv = lowerExpr(rhsNode, isAnyTy(resTy) ? nullptr : resTy);
        rv = coerce(rv, placeTypeOf(rv), resTy, n.line);
        emitCopyInto(res, rv, resTy, n.line);
        if (!c_->terminated) emitGoto(mergeB);
    }
    c_->cur = mergeB;
    c_->terminated = false;
    return Place::of(res);
}

Place Lowerer::lowerLogicalShortCircuit(const std::string& op, uint32_t lhsNode, uint32_t rhsNode,
                                        Ty expected, uint32_t line) {
    (void)expected;
    // 与旧执行器同律（两侧均求值；数值×数值返回 null，其余返回 bool 合取/析取）。
    Place lv = lowerExpr(lhsNode, nullptr);
    lv = coerce(lv, placeTypeOf(lv), tys_.any(), line);
    Place rv = lowerExpr(rhsNode, nullptr);
    rv = coerce(rv, placeTypeOf(rv), tys_.any(), line);
    const int opc = (op == "&&") ? MB_AND : MB_OR;
    Place r = emitBuiltinCall("$logic_op", {emitIntAny(opc, line), lv, rv}, true, line);
    return r;
}

Place Lowerer::lowerExpr(uint32_t nodeId, Ty expected) {
    const Node& n = node(nodeId);
    switch (n.kind) {
        case NodeKind::Literal: {
            const Slot& v = n.f[0];
            Ty ty = expected ? expected : tys_.any();
            if (!isAnyTy(ty)) {
                if (v.tag == Slot::Tag::Int) {
                    // main 常量池也参与函数体统一池的种子顺序
                    if (curScope_ == mainScope_) {
                        (void)sourceNumConst(true, v.ival, static_cast<double>(v.ival), n.line);
                    }
                    if (ty->kind == TyKind::F32 || ty->kind == TyKind::F64)
                        return emitConst(ty, ConstValue::make_float((double)v.ival), ty, n.line);
                    checkIntRange(ty, v.ival, n.line);
                    return emitConst(ty, ConstValue::make_int(v.ival), ty, n.line);
                }
                if (v.tag == Slot::Tag::BigInt) {
                    const std::string& txt = ast_.strAt(v.idx);
                    double dv = std::strtod(txt.c_str(), nullptr);
                    if (curScope_ == mainScope_) (void)sourceNumConst(false, 0, dv, n.line);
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
                    if (curScope_ == mainScope_) (void)sourceNumConst(false, 0, v.fval, n.line);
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
                case Slot::Tag::Int:
                    cv = sourceNumConst(true, v.ival, static_cast<double>(v.ival), n.line);
                    break;
                case Slot::Tag::BigInt:
                    cv = sourceNumConst(false, 0,
                                        std::strtod(ast_.strAt(v.idx).c_str(), nullptr), n.line);
                    break;
                case Slot::Tag::Float:
                    cv = sourceNumConst(false, 0, v.fval, n.line);
                    break;
                case Slot::Tag::Bool: cv = ConstValue::make_bool(v.ival != 0); break;
                case Slot::Tag::Str: cv = ConstValue::make_str(ast_.strAt(v.idx)); break;
                case Slot::Tag::Null: cv = ConstValue::make_none(); break;
                default: fail(n.line, "AST→MIR: 不支持的动态字面量");
            }
            return emitConst(tys_.any(), std::move(cv), tys_.any(), n.line);
        }
        case NodeKind::Identifier: {
            const std::string name = strOf(n.f[0], n.line);
            VarPath p = resolveVar(name);
            if (p.kind != VarPath::Unresolved) return readVarPath(p, expected, n.line);
            // 顶层函数作为值：构造闭包（无捕获环境）
            FuncId fid = mod_.find(name);
            if (fid.valid()) {
                const FuncDecl& fd = mod_.func(fid);
                if (!fd.is_builtin && !fd.is_extern) {
                    std::vector<Place> args;
                    args.push_back(emitIntAny(static_cast<int64_t>(fid.value), n.line));
                    args.push_back(emitNullAny(n.line));
                    Place cl = emitBuiltinCall("$closure_new", args, true, n.line);
                    if (expected && !isAnyTy(expected))
                        return coerce(cl, tys_.any(), expected, n.line);
                    return cl;
                }
            }
            // 未定义变量读：旧管线得到 none（bound_undefined_var）
            Place noneP = emitNoneAny(n.line);
            if (expected && !isAnyTy(expected))
                return coerce(noneP, tys_.any(), expected, n.line);
            return noneP;
        }
        case NodeKind::Parenthesized:
            return lowerExpr(nodeIdOf(n.f[0], n.line), expected);
        case NodeKind::BinaryOp: {
            const std::string op = strOf(n.f[0], n.line);
            const uint32_t lhsNode = nodeIdOf(n.f[1], n.line);
            const uint32_t rhsNode = nodeIdOf(n.f[2], n.line);
            if (op == "??") return lowerNullCoalesce(nodeId, expected);
            if (op == "&&" || op == "||")
                return lowerLogicalShortCircuit(op, lhsNode, rhsNode, expected, n.line);
            const int opc = binOpCode(op, n.line);
            // 静态类型跟踪驱动的协议绑定（类型已知且接收者类实现了对应 dunder）。
            {
                const char* dn = nullptr;
                if (op == "+") dn = "__add__";
                else if (op == "-") dn = "__sub__";
                else if (op == "*") dn = "__mul__";
                else if (op == "/") dn = "__div__";
                else if (op == "%") dn = "__mod__";
                else if (op == "==") dn = "__eq__";
                else if (op == "!=") dn = "__ne__";
                else if (op == "<") dn = "__lt__";
                else if (op == "<=") dn = "__le__";
                else if (op == ">") dn = "__gt__";
                else if (op == ">=") dn = "__ge__";
                const int lc = isNode(n.f[1]) ? classOfExpr(n.f[1].idx) : -1;
                if (dn && lc >= 0 && classHasMethod(lc, dn)) {
                    Place recv = lowerExpr(lhsNode, nullptr);
                    recv = coerce(recv, placeTypeOf(recv), tys_.any(), n.line);
                    Place arg = lowerExpr(rhsNode, nullptr);
                    arg = coerce(arg, placeTypeOf(arg), tys_.any(), n.line);
                    const int mid = mod_.intern_method(dn);
                    Place r = emitBuiltinCall(
                        "$method_call",
                        {recv, emitIntAny(mid, n.line), emitStrAny(dn, n.line), arg}, true,
                        n.line);
                    if (expected && !isAnyTy(expected))
                        return coerce(r, tys_.any(), expected, n.line);
                    return r;
                }
            }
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
            Place tv = lowerExpr(nodeIdOf(n.f[1], n.line), isAnyTy(resTy) ? nullptr : resTy);
            tv = coerce(tv, placeTypeOf(tv), resTy, n.line);
            emitCopyInto(res, tv, resTy, n.line);
            if (!c_->terminated) emitGoto(mergeB);
            c_->cur = elseB;
            c_->terminated = false;
            Place ev = lowerExpr(nodeIdOf(n.f[2], n.line), isAnyTy(resTy) ? nullptr : resTy);
            ev = coerce(ev, placeTypeOf(ev), resTy, n.line);
            emitCopyInto(res, ev, resTy, n.line);
            if (!c_->terminated) emitGoto(mergeB);
            c_->cur = mergeB;
            c_->terminated = false;
            return Place::of(res);
        }
        case NodeKind::FunctionCall:
            return lowerCallNode(nodeId, true);
        case NodeKind::MethodCall:
            return lowerMethodCall(nodeId, true);
        case NodeKind::LambdaExpr: {
            auto it = nodeScopes_.find(nodeId);
            if (it == nodeScopes_.end()) fail(n.line, "AST→MIR: lambda 作用域未预扫描");
            Place cl = closureForScope(it->second, n.line);
            if (expected && !isAnyTy(expected))
                return coerce(cl, tys_.any(), expected, n.line);
            return cl;
        }
        case NodeKind::FieldAccess: {
            Place obj = lowerExpr(nodeIdOf(n.f[0], n.line), nullptr);
            obj = coerce(obj, placeTypeOf(obj), tys_.any(), n.line);
            const std::string fname = strOf(n.f[1], n.line);
            const int fid = mod_.intern_field(fname);
            Place r = emitBuiltinCall("$obj_get", {obj, emitIntAny(fid, n.line)}, true, n.line);
            if (expected && !isAnyTy(expected))
                return coerce(r, tys_.any(), expected, n.line);
            return r;
        }
        case NodeKind::Array:
            return lowerArrayLiteral(n.f[0], n.line);
        case NodeKind::Dict:
            return lowerDictLiteral(n.f[0], n.line);
        case NodeKind::ArrayIndex:
        case NodeKind::ArrayIndexChain: {
            std::pair<Place, Place> t = lowerIndexTarget(nodeId);
            Place r = emitBuiltinCall("$index_get", {t.first, t.second}, true, n.line);
            if (expected && !isAnyTy(expected))
                return coerce(r, tys_.any(), expected, n.line);
            return r;
        }
        default:
            fail(n.line, std::string("AST→MIR: 子集暂不支持表达式节点 ") + kindName(n.kind));
    }
}

// ============================================================ 调用 lowering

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
        if (name == "to_bool" && isAnyTy(at)) {
            // to_bool 内建口径（qrt_truthy_of：空容器/err/闭包为真）≠ 条件判定 cast
            if (qotmir_builtin_exists("to_bool")) {
                FuncId callee = ensureGenericBuiltin("to_bool");
                return emitCall(callee, {a}, tys_.any(), true, n.line);
            }
        }
        if (isAnyTy(at)) {
            if (dst->kind == TyKind::U32) {
                Place tmp = emitCast(a, at, tys_.i64(), MC_ANY_TO_I64, n.line);
                return emitCast(tmp, tys_.i64(), dst, MC_I64_TO_U32, n.line);
            }
            return emitCast(a, at, dst, anyToScalarCast(dst), n.line);
        }
        Place boxed = coerce(a, at, tys_.any(), n.line);
        if (dst->kind == TyKind::U32) {
            Place tmp = emitCast(boxed, tys_.any(), tys_.i64(), MC_ANY_TO_I64, n.line);
            return emitCast(tmp, tys_.i64(), dst, MC_I64_TO_U32, n.line);
        }
        return emitCast(boxed, tys_.any(), dst, anyToScalarCast(dst), n.line);
    }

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
            if (!isIntTy(at) || !isIntTy(bt)) fail(n.line, name + " 标量实参必须是整数类型");
            Ty ct = branchCommonType(at, bt, n.line);
            a = coerce(a, at, ct, n.line);
            b = coerce(b, bt, ct, n.line);
            return emitBinTemp(name == "int_div" ? MB_IDIV : MB_IMOD, a, b, ct, n.line);
        }
        Place ba = coerce(a, at, tys_.any(), n.line);
        Place bb = coerce(b, bt, tys_.any(), n.line);
        FuncId callee = ensureInternalBuiltin(name, name == "int_div" ? QMIR_BI_INT_DIV
                                                                    : QMIR_BI_INT_MOD);
        return emitCall(callee, {ba, bb}, tys_.any(), needResult, n.line);
    }

    // 变量/全局中保存的可调用值（闭包）优先于同名函数/内建
    {
        VarPath vp = resolveVar(name);
        if (vp.kind != VarPath::Unresolved) {
            Place calleeVal = readVarPath(vp, nullptr, n.line);
            calleeVal = coerce(calleeVal, placeTypeOf(calleeVal), tys_.any(), n.line);
            std::vector<Place> callArgs;
            callArgs.push_back(calleeVal);
            for (uint32_t an : argNodes) {
                Place p = lowerExpr(an, nullptr);
                callArgs.push_back(coerce(p, placeTypeOf(p), tys_.any(), n.line));
            }
            Place r = emitBuiltinCall("$dyn_call", callArgs, true, n.line);
            return needResult ? r : r;
        }
    }

    // 内部 / 特殊内建
    const int bi = builtinIdFor(name);
    if (bi >= 0) {
        if (bi == QMIR_BI_OUTPUT) {
            // output 的协议方法绑定按静态类型已知（构造点/变量跟踪）展开：
            // 类型未知对象走既有默认 <Class> 输出（旧管线口径）。
            std::vector<Place> args;
            for (uint32_t an : argNodes) {
                const int cls = classOfExpr(an);
                Place p = lowerExpr(an, nullptr);
                p = coerce(p, placeTypeOf(p), tys_.any(), n.line);
                if (cls >= 0 && classHasMethod(cls, "__to_str")) {
                    const int mid = mod_.intern_method("__to_str");
                    p = emitBuiltinCall("$method_call",
                                        {p, emitIntAny(mid, n.line),
                                         emitStrAny("__to_str", n.line)},
                                        true, n.line);
                }
                args.push_back(p);
            }
            FuncId callee = mod_.find("builtin:output");
            if (!callee.valid()) fail(n.line, "内部错误: 内建未注册: output");
            return emitCall(callee, args, tys_.any(), true, n.line);
        }
        if (bi == QMIR_BI_STR && argNodes.size() == 1) {
            const int cls = classOfExpr(argNodes[0]);
            Place p = lowerExpr(argNodes[0], nullptr);
            p = coerce(p, placeTypeOf(p), tys_.any(), n.line);
            if (cls >= 0 && classHasMethod(cls, "__to_str")) {
                const int mid = mod_.intern_method("__to_str");
                return emitBuiltinCall("$method_call",
                                       {p, emitIntAny(mid, n.line),
                                        emitStrAny("__to_str", n.line)},
                                       true, n.line);
            }
            FuncId callee = mod_.find("builtin:str");
            if (!callee.valid()) fail(n.line, "内部错误: 内建未注册: str");
            return emitCall(callee, {p}, tys_.any(), true, n.line);
        }
        std::vector<Place> args;
        for (uint32_t an : argNodes) {
            Place p = lowerExpr(an, nullptr);
            args.push_back(coerce(p, placeTypeOf(p), tys_.any(), n.line));
        }
        FuncId callee = mod_.find("builtin:" + name);
        if (!callee.valid()) fail(n.line, "内部错误: 内建未注册: " + name);
        return emitCall(callee, args, tys_.any(), true, n.line);
    }

    // builtins.toml 全量内建
    if (qotmir_builtin_exists(name.c_str())) {
        FuncId callee = ensureGenericBuiltin(name);
        std::vector<Place> args;
        for (uint32_t an : argNodes) {
            Place p = lowerExpr(an, nullptr);
            args.push_back(coerce(p, placeTypeOf(p), tys_.any(), n.line));
        }
        return emitCall(callee, args, tys_.any(), true, n.line);
    }

    FuncId fid = mod_.find(name);
    if (!fid.valid()) fail(n.line, "AST→MIR: 子集未支持函数/内建 '" + name + "'");
    const FuncDecl& fd = mod_.func(fid);
    if (fd.is_extern) fail(n.line, "AST→MIR: 不支持 extern 函数 " + name);
    if (fd.is_builtin) {
        fail(n.line, "AST→MIR: 未注册内建 " + name);
    }
    const uint32_t nUser = fd.user_params;
    const bool sugar = fd.param_required >= 0 || fd.param_rest_idx >= 0;
    const bool typedParams = nUser > 0 && !isAnyTy(fd.sig.params[0]);
    std::vector<Place> args;
    args.reserve(nUser + 2);
    if (typedParams) {
        if (argNodes.size() != nUser)
            fail(n.line, "AST→MIR: 调用 " + name + " 实参数量不匹配（需要 " +
                             std::to_string(nUser) + "，实际 " +
                             std::to_string(argNodes.size()) + "）");
        for (uint32_t i = 0; i < nUser; ++i) {
            Ty want = fd.sig.params[i];
            Place p = lowerExpr(argNodes[i], want);
            p = coerce(p, placeTypeOf(p), want, n.line);
            args.push_back(p);
        }
    } else if (sugar) {
        const int32_t nFixed = fd.param_rest_idx >= 0 ? fd.param_rest_idx
                                                      : static_cast<int32_t>(nUser);
        const int32_t required = fd.param_required >= 0 ? fd.param_required : 0;
        for (int32_t i = 0; i < nFixed; ++i) {
            if (i < static_cast<int32_t>(argNodes.size())) {
                Place p = lowerExpr(argNodes[static_cast<size_t>(i)], nullptr);
                args.push_back(coerce(p, placeTypeOf(p), tys_.any(), n.line));
            } else if (i >= required) {
                args.push_back(emitNullAny(n.line));
            } else {
                args.push_back(emitNoneAny(n.line));
            }
        }
        if (fd.param_rest_idx >= 0) {
            std::vector<Place> extras;
            for (int32_t i = nFixed; i < static_cast<int32_t>(argNodes.size()); ++i) {
                Place p = lowerExpr(argNodes[static_cast<size_t>(i)], nullptr);
                extras.push_back(coerce(p, placeTypeOf(p), tys_.any(), n.line));
            }
            Place arr = emitBuiltinCall("$arr_new", extras, true, n.line);
            args.push_back(arr);
        } else {
            for (int32_t i = nFixed; i < static_cast<int32_t>(argNodes.size()); ++i) {
                Place p = lowerExpr(argNodes[static_cast<size_t>(i)], nullptr);
                (void)p;  // 多余实参求值副作用，随后丢弃
            }
        }
    } else {
        for (uint32_t i = 0; i < nUser; ++i) {
            if (i < argNodes.size()) {
                Place p = lowerExpr(argNodes[i], nullptr);
                args.push_back(coerce(p, placeTypeOf(p), tys_.any(), n.line));
            } else {
                args.push_back(emitNoneAny(n.line));
            }
        }
        for (size_t i = nUser; i < argNodes.size(); ++i) {
            Place p = lowerExpr(argNodes[i], nullptr);
            (void)p;
        }
    }
    // 隐藏环境实参：genv 当前函数参数；cenv 顶层函数无捕获 = null
    {
        LocalId genvCopy = newLocal(tys_.any());
        emitCopyInto(genvCopy, Place::of(c_->genvLocal), tys_.any(), n.line);
        args.push_back(Place::of(genvCopy));
        args.push_back(emitNullAny(n.line));
    }
    const Ty rt = fd.sig.ret ? fd.sig.ret : tys_.any();
    const bool voidRet = rt->kind == TyKind::None;
    return emitCall(fid, args, rt, needResult && !voidRet, n.line);
}

Place Lowerer::lowerMethodCall(uint32_t callNode, bool needResult) {
    (void)needResult;
    const Node& n = node(callNode);
    Place recv = lowerExpr(nodeIdOf(n.f[0], n.line), nullptr);
    recv = coerce(recv, placeTypeOf(recv), tys_.any(), n.line);
    std::vector<Place> args;
    args.push_back(recv);
    const std::string mname = strOf(n.f[1], n.line);
    const int mid = mod_.intern_method(mname);
    args.push_back(emitIntAny(mid, n.line));
    args.push_back(emitStrAny(mname, n.line));
    if (isList(n.f[2])) {
        for (const Slot& a : listOf(n.f[2].idx)) {
            Place p = lowerExpr(nodeIdOf(a, n.line), nullptr);
            args.push_back(coerce(p, placeTypeOf(p), tys_.any(), n.line));
        }
    }
    return emitBuiltinCall("$method_call", args, true, n.line);
}

void Lowerer::lowerFieldAssign(uint32_t nodeId) {
    const Node& n = node(nodeId);
    Place obj = lowerExpr(nodeIdOf(n.f[0], n.line), nullptr);
    obj = coerce(obj, placeTypeOf(obj), tys_.any(), n.line);
    Place val = lowerExpr(nodeIdOf(n.f[2], n.line), nullptr);
    val = coerce(val, placeTypeOf(val), tys_.any(), n.line);
    const std::string fname = strOf(n.f[1], n.line);
    const int fid = mod_.intern_field(fname);
    emitBuiltinCall("$obj_set", {obj, emitIntAny(fid, n.line), val}, false, n.line);
}

// ============================================================ 语句 lowering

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
        case NodeKind::ArrayDeclaration:
        case NodeKind::DictDeclaration: {
            const std::string name = strOf(n.f[0], n.line);
            VarPath vp = resolveVar(name);
            Place v = n.kind == NodeKind::ArrayDeclaration
                          ? lowerArrayLiteral(n.f[1], n.line)
                          : lowerDictLiteral(n.f[1], n.line);
            if (vp.kind != VarPath::Unresolved) assignPathValue(vp, v, placeTypeOf(v), n.line);
            setVarClass(name, -1);
            return;
        }
        case NodeKind::VarDeclaration:
        case NodeKind::ConstDeclaration: {
            const std::string name = strOf(n.f[0], n.line);
            VarPath vp = resolveVar(name);
            if (vp.kind == VarPath::Unresolved) return;
            Ty targetTy = vp.ty ? vp.ty : tys_.any();
            const int initClass = isNode(n.f[1]) ? classOfExpr(n.f[1].idx) : -1;
            Place v;
            if (isNode(n.f[1])) {
                v = lowerExpr(n.f[1].idx, isAnyTy(targetTy) ? nullptr : targetTy);
                v = coerce(v, placeTypeOf(v), targetTy, n.line);
            } else {
                v = isAnyTy(targetTy)
                        ? emitNullAny(n.line)
                        : emitConst(targetTy, defaultConstFor(targetTy), targetTy, n.line);
            }
            assignPathValue(vp, v, targetTy, n.line);
            setVarClass(name, initClass);
            return;
        }
        case NodeKind::TypedVarDeclaration: {
            const std::string tname = strOf(n.f[0], n.line);
            const std::string name = strOf(n.f[1], n.line);
            Ty ty = tyFromName(tname, n.line);
            VarPath vp = resolveVar(name);
            if (vp.kind == VarPath::Unresolved)
                fail(n.line, "AST→MIR: 可鉴符变量 '" + name + "' 仅支持函数/全局本地声明");
            if (vp.ty && !isAnyTy(vp.ty) && vp.ty != ty)
                fail(n.line, "变量 '" + name + "' 声明类型冲突");
            Place v;
            if (isNode(n.f[2])) {
                v = lowerExpr(n.f[2].idx, ty);
                v = coerce(v, placeTypeOf(v), ty, n.line);
            } else {
                v = emitConst(ty, defaultConstFor(ty), ty, n.line);
            }
            if (vp.kind == VarPath::OwnLocal) emitCopyInto(vp.local, v, ty, n.line);
            else assignPathValue(vp, v, ty, n.line);
            setVarClass(name, -1);
            return;
        }
        case NodeKind::Assignment: {
            const std::string name = strOf(n.f[0], n.line);
            VarPath vp = resolveVar(name);
            if (vp.kind == VarPath::Unresolved) {
                Place p = lowerExpr(nodeIdOf(n.f[1], n.line), nullptr);
                (void)p;
                return;
            }
            const int rhsClass = classOfExpr(nodeIdOf(n.f[1], n.line));
            Ty targetTy = vp.ty ? vp.ty : tys_.any();
            Place v = lowerExpr(nodeIdOf(n.f[1], n.line),
                                isAnyTy(targetTy) ? nullptr : targetTy);
            v = coerce(v, placeTypeOf(v), targetTy, n.line);
            assignPathValue(vp, v, targetTy, n.line);
            setVarClass(name, rhsClass);
            return;
        }
        case NodeKind::FunctionCallStatement: {
            const uint32_t callNode = nodeIdOf(n.f[0], n.line);
            lowerCallNode(callNode, true);
            return;
        }
        case NodeKind::MethodCallStatement: {
            const uint32_t callNode = nodeIdOf(n.f[0], n.line);
            lowerMethodCall(callNode, true);
            return;
        }
        case NodeKind::StaticMethodCallStatement:
            fail(n.line, "AST→MIR: 残留静态模块调用（require 需先内联/合并）");
        case NodeKind::ArrayAssignment:
            lowerIndexAssign(nodeId);
            return;
        case NodeKind::FieldAssignment:
            lowerFieldAssign(nodeId);
            return;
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
                    Place v = isAnyTy(rt) ? emitNullAny(n.line)
                                          : emitConst(rt, defaultConstFor(rt), rt, n.line);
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
        case NodeKind::TypedFuncDeclaration: {
            auto it = nodeScopes_.find(nodeId);
            if (it == nodeScopes_.end()) return;
            Scope* target = it->second;
            if (curScope_ && curScope_->isMain && target->isTopFunc) return;  // 顶层函数 hoist
            if (target->isTopFunc) return;
            const std::string fname = strOf(n.f[1], n.line);
            Place cl = closureForScope(target, n.line);
            assignVarByName(fname, cl, n.line);
            return;
        }
        case NodeKind::ClassDeclaration:
            return;
        case NodeKind::RequireStatement:
            fail(n.line, "AST→MIR: require 需先内联/合并（.qmod 未加载）");
        default:
            fail(n.line, std::string("AST→MIR: Round 2 子集暂不支持语句节点 ") +
                             kindName(n.kind));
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
        if (el.kind == NodeKind::ElseClause && isList(el.f[0])) lowerStmts(listOf(el.f[0].idx));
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

void Lowerer::lowerFor(uint32_t nodeId) {
    const Node& n = node(nodeId);
    const std::string varName = strOf(n.f[0], n.line);
    setVarClass(varName, -1);
    VarPath varPath = resolveVar(varName);
    if (varPath.kind == VarPath::Unresolved) {
        // 顶层 for 循环变量可能是全局
        auto it = globalIndex_.find(varName);
        if (it != globalIndex_.end()) {
            varPath.kind = VarPath::Global;
            varPath.envIdx = it->second;
            varPath.ty = tys_.any();
        } else {
            fail(n.line, "for 循环变量 '" + varName + "' 未声明");
        }
    }
    if (varPath.kind == VarPath::OwnLocal && !isAnyTy(varPath.ty))
        fail(n.line, "for 循环变量 '" + varName + "' 类型须为动态 any");
    const uint32_t iterNode = nodeIdOf(n.f[1], n.line);
    const Node& rn = node(iterNode);
    Ty any = tys_.any();

    auto storeLoopVar = [&](Place val, uint32_t line) {
        assignPathValue(varPath, val, placeTypeOf(val), line);
    };
    auto readLoopVar = [&](uint32_t line) -> Place {
        return readVarPath(varPath, nullptr, line);
    };

    // 带 by 步长的区间 / 序列
    if (rn.kind == NodeKind::RangeExpr || rn.kind == NodeKind::SteppedExpr) {
        double stepD = 1.0;
        bool hasExplicitStep = false;
        uint32_t startNode = 0, endNode = 0, stepNode = 0;
        bool hasStart = false;
        if (rn.kind == NodeKind::RangeExpr) {
            startNode = nodeIdOf(rn.f[0], rn.line);
            endNode = nodeIdOf(rn.f[1], rn.line);
            hasStart = true;
            if (isNode(rn.f[2])) {
                stepNode = rn.f[2].idx;
                hasExplicitStep = true;
            }
        } else {
            // SteppedExpr: base / step；区间形态只有 by 给在范围外时
            endNode = nodeIdOf(rn.f[0], rn.line);
            hasStart = false;
            stepNode = nodeIdOf(rn.f[1], rn.line);
            hasExplicitStep = true;
        }
        if (hasExplicitStep) {
            if (!constNumOf(stepNode, &stepD))
                fail(rn.line, "for 的 by 步长必须是编译期数字字面量");
            if (stepD == 0.0) fail(n.line, "for 步长不能为 0");
            if (rn.kind == NodeKind::SteppedExpr && std::floor(stepD) != stepD)
                fail(rn.line, "for 序列步长必须是整数");
        }
        // 对于 SteppedExpr：base 既可能是数字（0..E by S）也可能是序列（a by S）
        Ty stepTy = (rn.kind == NodeKind::SteppedExpr) ? tys_.any() : tys_.any();
        (void)stepTy;
        BlockId numericB = newBlock();
        BlockId seqB = newBlock();
        BlockId endB = newBlock();
        LocalId baseAny = newLocal(any);
        {
            Place baseP = hasStart ? lowerExpr(startNode, nullptr)
                                   : lowerExpr(endNode, nullptr);
            baseP = coerce(baseP, placeTypeOf(baseP), any, n.line);
            emitCopyInto(baseAny, baseP, any, n.line);
        }
        if (rn.kind == NodeKind::RangeExpr) {
            // 区间：直接进入数值循环（start..end），支持小数步长
            emitGoto(numericB);
        } else {
            BlockId isNumCheck = c_->cur;
            (void)isNumCheck;
            Place isNum = emitBuiltinCall("$is_number", {Place::of(baseAny)}, true, n.line);
            Place isNumB = toBool(isNum, any, n.line);
            emitCondBranch(isNumB, numericB, seqB, n.line);
        }

        auto emitNumericLoop = [&](Place startP, Place limitP, uint32_t line) {
            LocalId counter = newLocal(any);
            emitCopyInto(counter, startP, any, line);
            LocalId limit = newLocal(any);
            emitCopyInto(limit, limitP, any, line);
            BlockId condB = newBlock(), bodyB = newBlock(), stepB = newBlock();
            emitGoto(condB);
            c_->cur = condB;
            c_->terminated = false;
            Place cmp = emitBinTemp(stepD > 0 ? MB_LT : MB_GT, Place::of(counter),
                                    Place::of(limit), any, line);
            Place condBool = toBool(cmp, any, line);
            emitCondBranch(condBool, bodyB, endB, line);
            c_->cur = bodyB;
            c_->terminated = false;
            storeLoopVar(Place::of(counter), line);
            c_->loops.emplace_back(stepB, endB);
            if (isList(n.f[2])) lowerStmts(listOf(n.f[2].idx));
            c_->loops.pop_back();
            if (!c_->terminated) emitGoto(stepB);
            c_->cur = stepB;
            c_->terminated = false;
            // 旧 bytecode 的步长常量在循环体之后才入常量池；kind 走统一池口径。
            Place stepP;
            if (rn.kind == NodeKind::RangeExpr)
                stepP = emitLoopNumAny(false, 0, stepD, line);
            else
                stepP = emitLoopNumAny(true, static_cast<int64_t>(stepD),
                                       static_cast<double>(stepD), line);
            Place next = emitBinTemp(MB_ADD, Place::of(counter), stepP, any, line);
            emitCopyInto(counter, next, any, line);
            emitGoto(condB);
        };
        auto emitSeqLoop = [&](Place seqP, uint32_t line) {
            LocalId seq = newLocal(any);
            emitCopyInto(seq, seqP, any, line);
            Place lenP = emitBuiltinCall("$iter_len", {Place::of(seq)}, true, line);
            LocalId len = newLocal(any);
            emitCopyInto(len, lenP, any, line);
            LocalId idx = newLocal(any);
            if (stepD > 0) {
                emitCopyInto(idx, emitLoopNumAny(true, 0, 0.0, line), any, line);
            } else {
                Place one = emitLoopNumAny(true, 1, 1.0, line);
                Place lm1 = emitBinTemp(MB_SUB, Place::of(len), one, any, line);
                emitCopyInto(idx, lm1, any, line);
            }
            BlockId condB = newBlock(), bodyB = newBlock(), stepB = newBlock();
            emitGoto(condB);
            c_->cur = condB;
            c_->terminated = false;
            Place zero = emitLoopNumAny(true, 0, 0.0, line);
            Place cmp = (stepD > 0)
                            ? emitBinTemp(MB_LT, Place::of(idx), Place::of(len), any, line)
                            : emitBinTemp(MB_GE, Place::of(idx), zero, any, line);
            Place condBool = toBool(cmp, any, line);
            emitCondBranch(condBool, bodyB, endB, line);
            c_->cur = bodyB;
            c_->terminated = false;
            Place elem = emitBuiltinCall("$index_get", {Place::of(seq), Place::of(idx)}, true,
                                         line);
            storeLoopVar(elem, line);
            c_->loops.emplace_back(stepB, endB);
            if (isList(n.f[2])) lowerStmts(listOf(n.f[2].idx));
            c_->loops.pop_back();
            if (!c_->terminated) emitGoto(stepB);
            c_->cur = stepB;
            c_->terminated = false;
            Place stepP = emitLoopNumAny(true, static_cast<int64_t>(stepD),
                                         static_cast<double>(stepD), line);
            Place next = emitBinTemp(MB_ADD, Place::of(idx), stepP, any, line);
            emitCopyInto(idx, next, any, line);
            emitGoto(condB);
        };

        // 数值分支
        c_->cur = numericB;
        c_->terminated = false;
        if (rn.kind == NodeKind::RangeExpr) {
            // start 已求值到 baseAny；区间直接走数值循环并结束
            Place endP = lowerExpr(endNode, nullptr);
            emitNumericLoop(Place::of(baseAny), endP, n.line);
            c_->cur = endB;
            c_->terminated = false;
            return;
        }
        // 0..E by S：baseAny 是数字；limit = iter_len(E)（负/0 长度由原语钳制）
        {
            Place limit = emitBuiltinCall("$iter_len", {Place::of(baseAny)}, true, n.line);
            Place zero = emitLoopNumAny(true, 0, 0.0, n.line);
            emitNumericLoop(zero, limit, n.line);
        }
        c_->cur = seqB;
        c_->terminated = false;
        {
            Place seq = emitBuiltinCall("$for_keys", {Place::of(baseAny)}, true, n.line);
            emitSeqLoop(seq, n.line);
        }
        c_->cur = endB;
        c_->terminated = false;
        return;
    }

    // 普通 for-in
    {
        LocalId rangeTmp = newLocal(any);
        Place rp = lowerExpr(iterNode, nullptr);
        emitCopyInto(rangeTmp, coerce(rp, placeTypeOf(rp), any, n.line), any, n.line);
        Place isnum = emitBuiltinCall("$is_number", {Place::of(rangeTmp)}, true, n.line);
        Place isnumB = toBool(isnum, placeTypeOf(isnum), n.line);
        BlockId numB = newBlock(), seqB = newBlock(), endB = newBlock();
        emitCondBranch(isnumB, numB, seqB, n.line);
        auto emitLoop = [&](Place limitP, bool isNumeric, Place seqP) {
            LocalId idx = newLocal(any);
            emitCopyInto(idx, emitLoopNumAny(true, 0, 0.0, n.line), any, n.line);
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
                storeLoopVar(Place::of(idx), n.line);
            } else {
                Place elem =
                    emitBuiltinCall("$index_get", {seqP, Place::of(idx)}, true, n.line);
                storeLoopVar(elem, n.line);
            }
            c_->loops.emplace_back(stepB, endB);
            if (isList(n.f[2])) lowerStmts(listOf(n.f[2].idx));
            c_->loops.pop_back();
            if (!c_->terminated) emitGoto(stepB);
            c_->cur = stepB;
            c_->terminated = false;
            Place one = emitLoopNumAny(true, 1, 1.0, n.line);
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
        (void)readLoopVar;
    }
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
    // try body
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
    // dispatch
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
            const std::string cvName = ast_.strAt(n.f[1].idx);
            VarPath cvp = resolveVar(cvName);
            if (cvp.kind != VarPath::Unresolved) {
                LocalId th = newLocal(tys_.any());
                Statement s;
                s.op = Op::Assign;
                s.place = Place::of(th);
                s.rvalue.op = Op::Thrown;
                s.rvalue.result_ty = tys_.any();
                s.span.line = n.line;
                emit(std::move(s));
                assignPathValue(cvp, Place::of(th), tys_.any(), n.line);
            }
        }
        uint32_t slotCatch = slotMain;
        if (hasFinally) {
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
    // try normal exit
    c_->cur = tryExitB;
    c_->terminated = false;
    if (hasFinally) {
        Place act0 = emitConst(tys_.i32(), ConstValue::make_int(0), tys_.i32(), n.line);
        emitCopyInto(mainFrame.pendingAction, act0, tys_.i32(), n.line);
        emitGoto(mainFrame.finallyB);
    } else {
        emitGoto(afterB);
    }
    // finally body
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

// ============================================================ 作用域体 lowering

void Lowerer::finishFunction(FnCtx& ctx) {
    c_ = &ctx;
    if (!ctx.terminated) {
        const Ty rt = ctx.retTy;
        const bool isNone = rt && rt->kind == TyKind::None;
        if (!isNone) {
            Place v = isAnyTy(rt) ? emitNullAny(0)
                                  : emitConst(rt, defaultConstFor(rt), rt, 0);
            emitCopyInto(LocalId(0), v, rt, 0);
        }
        Terminator t;
        t.op = Op::Return;
        t.place = isNone ? Place{} : Place::of(LocalId(0));
        setTerm(std::move(t));
    }
    rebuild_preds(*ctx.body);
}

void Lowerer::lowerScopeBody(Scope* sc) {
    FnCtx ctx;
    ctx.scope = sc;
    ctx.func = sc->func;
    FuncDecl& fd = mod_.func(sc->func);
    ctx.body = &fd.body;
    ctx.retTy = sc->retTy ? sc->retTy : tys_.any();
    const uint32_t nUser = fd.user_params;
    ctx.genvLocal = LocalId(1 + nUser);
    ctx.cenvLocal = LocalId(2 + nUser);
    ctx.cur = Body::entry();
    ctx.terminated = false;
    c_ = &ctx;
    curScope_ = sc;
    if (ctx.retTy && isAnyTy(ctx.retTy)) {
        Place z = emitNullAny(0);
        emitCopyInto(LocalId(0), z, ctx.retTy, 0);
    }
    // 参数局部槽映射（make_empty_body 已创建 1..arg_count）
    for (uint32_t i = 0; i < sc->paramNames.size() && i < nUser; ++i) {
        sc->localIds[sc->paramNames[i]] = LocalId(1 + i);
        sc->localTys[sc->paramNames[i]] =
            (i < fd.sig.params.size()) ? fd.sig.params[i] : tys_.any();
    }
    // 帧环境（若存在捕获变量）
    if (sc->frameEnv) {
        std::vector<Place> args;
        {
            LocalId ctmp = newLocal(tys_.any());
            emitCopyInto(ctmp, Place::of(ctx.cenvLocal), tys_.any(), 0);
            args.push_back(Place::of(ctmp));
        }
        args.push_back(emitIntAny(static_cast<int64_t>(sc->captured.size()), 0));
        Place fenvP = emitBuiltinCall("$env_new", args, true, 0);
        sc->fenvLocal = fenvP.local;
        // 捕获参数写入槽
        for (uint32_t i = 0; i < sc->paramNames.size(); ++i) {
            const std::string& pn = sc->paramNames[i];
            auto es = sc->envSlot.find(pn);
            if (es == sc->envSlot.end()) continue;
            if (i >= nUser) break;
            Place pv = Place::of(LocalId(1 + i));
            Ty pty = fd.sig.params[i];
            Place anyv = coerce(pv, pty, tys_.any(), 0);
            emitBuiltinCall("$env_set",
                            {Place::of(sc->fenvLocal), emitIntAny(es->second, 0), anyv},
                            false, 0);
        }
    }
    predeclareAndPreinit(sc);
    if (sc->isLambda) {
        const Node& ln = node(sc->nodeId);
        if (!isNode(ln.f[1])) fail(ln.line, "AST→MIR: lambda 缺少表达式体");
        Place v = lowerExpr(ln.f[1].idx, nullptr);
        v = coerce(v, placeTypeOf(v), ctx.retTy, ln.line);
        emitCopyInto(LocalId(0), v, ctx.retTy, ln.line);
        Terminator t;
        t.op = Op::Return;
        t.place = Place::of(LocalId(0));
        setTerm(std::move(t));
    } else {
        const Node& fn = node(sc->nodeId);
        Slot bodySlot;
        if (fn.kind == NodeKind::TypedFuncDeclaration) bodySlot = fn.f[5];
        else bodySlot = fn.f[3];
        if (isList(bodySlot)) lowerStmts(listOf(bodySlot.idx));
    }
    finishFunction(ctx);
    c_ = nullptr;
    curScope_ = nullptr;
}

void Lowerer::lowerLambdaScope(Scope* sc) {
    // 与普通 scope 相同，差别只在体为表达式（lowerScopeBody 已分支处理）
    lowerScopeBody(sc);
}

void Lowerer::lowerCtorScope(Scope* sc) {
    FnCtx ctx;
    ctx.scope = sc;
    ctx.func = sc->func;
    FuncDecl& fd = mod_.func(sc->func);
    ctx.body = &fd.body;
    ctx.retTy = sc->retTy ? sc->retTy : tys_.any();
    const uint32_t nUser = fd.user_params;
    ctx.genvLocal = LocalId(1 + nUser);
    ctx.cenvLocal = LocalId(2 + nUser);
    ctx.cur = Body::entry();
    ctx.terminated = false;
    c_ = &ctx;
    curScope_ = sc;
    if (ctx.retTy && isAnyTy(ctx.retTy)) {
        Place z = emitNullAny(0);
        emitCopyInto(LocalId(0), z, ctx.retTy, 0);
    }
    for (uint32_t i = 0; i < sc->paramNames.size() && i < nUser; ++i) {
        sc->localIds[sc->paramNames[i]] = LocalId(1 + i);
        sc->localTys[sc->paramNames[i]] = tys_.any();
    }
    if (sc->frameEnv) {
        std::vector<Place> args;
        {
            LocalId ctmp = newLocal(tys_.any());
            emitCopyInto(ctmp, Place::of(ctx.cenvLocal), tys_.any(), 0);
            args.push_back(Place::of(ctmp));
        }
        args.push_back(emitIntAny(static_cast<int64_t>(sc->captured.size()), 0));
        Place fenvP = emitBuiltinCall("$env_new", args, true, 0);
        sc->fenvLocal = fenvP.local;
        for (uint32_t i = 0; i < sc->paramNames.size(); ++i) {
            const std::string& pn = sc->paramNames[i];
            auto es = sc->envSlot.find(pn);
            if (es == sc->envSlot.end()) continue;
            Place anyv = coerce(Place::of(LocalId(1 + i)), tys_.any(), tys_.any(), 0);
            emitBuiltinCall("$env_set",
                            {Place::of(sc->fenvLocal), emitIntAny(es->second, 0), anyv},
                            false, 0);
        }
    }
    // 预声明：先为 this 局部槽建好（若未被捕获）
    if (!sc->envSlot.count("this")) {
        LocalId th = newLocal(tys_.any(), true);
        sc->localIds["this"] = th;
        sc->localTys["this"] = tys_.any();
    }
    predeclareAndPreinit(sc);
    // 创建对象实例并绑定 this
    Place obj = emitBuiltinCall("$obj_new", {emitIntAny(sc->ctorTid, 0)}, true, 0);
    assignVarByName("this", obj, 0);
    // 字段默认值（声明顺序）
    if (sc->ctorTid >= 0 && static_cast<size_t>(sc->ctorTid) < classFields_.size()) {
        for (const FieldInfo& fi : classFields_[static_cast<size_t>(sc->ctorTid)]) {
            if (!isNode(fi.init)) continue;
            Place val = lowerExpr(fi.init.idx, nullptr);
            val = coerce(val, placeTypeOf(val), tys_.any(), fi.line);
            VarPath tvp = resolveVar("this");
            Place objRead = readVarPath(tvp, nullptr, fi.line);
            const int fid = mod_.field_id(fi.name);
            emitBuiltinCall("$obj_set", {objRead, emitIntAny(fid, fi.line), val}, false,
                            fi.line);
        }
    }
    // init 方法体
    if (sc->ctorInitNode) {
        const Node& m = node(sc->ctorInitNode);
        if (isList(m.f[3])) lowerStmts(listOf(m.f[3].idx));
    }
    if (!ctx.terminated) {
        VarPath tvp = resolveVar("this");
        Place objRead = readVarPath(tvp, nullptr, 0);
        emitCopyInto(LocalId(0), objRead, tys_.any(), 0);
        Terminator t;
        t.op = Op::Return;
        t.place = Place::of(LocalId(0));
        setTerm(std::move(t));
    }
    finishFunction(ctx);
    c_ = nullptr;
    curScope_ = nullptr;
}

// ============================================================ 顶层驱动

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
        {"$arr_new", QMIR_BI_ARR_NEW},
        {"$dict_new", QMIR_BI_DICT_NEW},
        {"$index_get", QMIR_BI_INDEX_GET},
        {"$index_set", QMIR_BI_INDEX_SET},
        {"$is_number", QMIR_BI_IS_NUMBER},
        {"$iter_len", QMIR_BI_ITER_LEN},
        {"$for_keys", QMIR_BI_FOR_KEYS},
        {"$env_new", QMIR_BI_ENV_NEW},
        {"$env_get", QMIR_BI_ENV_GET},
        {"$env_set", QMIR_BI_ENV_SET},
        {"$env_up_get", QMIR_BI_ENV_UP_GET},
        {"$env_up_set", QMIR_BI_ENV_UP_SET},
        {"$closure_new", QMIR_BI_CLOSURE_NEW},
        {"$dyn_call", QMIR_BI_DYN_CALL},
        {"$obj_new", QMIR_BI_OBJ_NEW},
        {"$obj_get", QMIR_BI_OBJ_GET},
        {"$obj_set", QMIR_BI_OBJ_SET},
        {"$method_call", QMIR_BI_METHOD_CALL},
        {"$none_val", QMIR_BI_NONE_VAL},
        {"$logic_op", QMIR_BI_LOGIC_OP},
    };
    try {
        const Node& rootNode = ast_.nodeAt(root);
        if (!isList(rootNode.f[0])) fail(0, "根节点缺少语句列表");
        const std::vector<Slot>& stmts = listOf(rootNode.f[0].idx);
        // 注册全部内部/通用内建函数实体
        for (const auto& kv : builtins_) {
            FnSig sig;
            sig.ret = tys_.any();
            sig.variadic = true;
            sig.params.push_back(tys_.any());
            FuncId fid = mod_.add_builtin(kv.second, "builtin:" + kv.first, sig);
            internalBuiltins_[kv.first] = fid;
        }
        // main scope
        scopeStore_.emplace_back();
        mainScope_ = &scopeStore_.back();
        mainScope_->isMain = true;
        mainScope_->retTy = tys_.none();
        {
            FnSig msig;
            msig.ret = tys_.none();
            msig.params.push_back(tys_.any());
            msig.params.push_back(tys_.any());
            FuncId mainId = mod_.add_user("<main>", msig);
            mainScope_->func = mainId;
            FuncDecl& mfd = mod_.func(mainId);
            mfd.user_params = 0;
            mod_.set_entry(mainId);
        }
        // 全局名收集 + 预扫描
        collectGlobalsStmts(stmts);
        mod_.global_count = static_cast<uint32_t>(globalNames_.size());
        for (const Slot& st : stmts) {
            if (!isNode(st)) continue;
            scanTopLevelStmt(st.idx);
        }
        resolveCaptures();
        // 降低 main
        {
            FnCtx ctx;
            ctx.scope = mainScope_;
            ctx.func = mainScope_->func;
            ctx.body = &mod_.func(mainScope_->func).body;
            ctx.retTy = tys_.none();
            ctx.genvLocal = LocalId(1);
            ctx.cenvLocal = LocalId(2);
            ctx.cur = Body::entry();
            ctx.terminated = false;
            c_ = &ctx;
            curScope_ = mainScope_;
            predeclareAndPreinit(mainScope_);
            // 顶层可鉴符全局槽初值（按声明类型零值/默认值装箱；随后按源码顺序执行声明）
            for (const auto& kv : typedGlobals_) {
                auto gi = globalIndex_.find(kv.first);
                if (gi == globalIndex_.end()) continue;
                Ty t = tyFromName(kv.second, 0);
                Place dv = emitConst(t, defaultConstFor(t), t, 0);
                Place boxed = coerce(dv, t, tys_.any(), 0);
                emitBuiltinCall("$env_set",
                                {Place::of(ctx.genvLocal), emitIntAny(gi->second, 0), boxed},
                                false, 0);
            }
            lowerStmts(stmts);
            finishFunction(ctx);
            c_ = nullptr;
            curScope_ = nullptr;
        }
        // 降低其余作用域（顶层函数 / 方法 / 构造器 / lambda）
        for (Scope* sc : allScopes_) {
            if (sc == mainScope_) continue;
            if (sc->isCtor) lowerCtorScope(sc);
            else if (sc->isLambda) lowerLambdaScope(sc);
            else lowerScopeBody(sc);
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
