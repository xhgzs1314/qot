#include "qot/qbe_lower.h"
#if defined(__GNUC__)
// LowerHook 分派必须穷尽：漏写一个枚举值即编译错误（单一真相源约束）。
#pragma GCC diagnostic error "-Wswitch"
#endif

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "qbe_lib.h"  // vendored QBE 1.3 library API
#include "qot/mir_ops.h"
#include "qot/mir_rt.h"
#include "qot/ops_gen.h"

namespace qotc {
namespace {

struct LowerFail {
    std::string msg;
};

bool isAnyTy(Ty t) { return t && (t->kind == TyKind::Any || t->kind == TyKind::Top); }

const char* qcls(Ty t) {
    if (!t) return "w";
    switch (t->kind) {
        case TyKind::I32:
        case TyKind::U32:
        case TyKind::Bool:
            return "w";
        case TyKind::F32:
            return "s";
        case TyKind::F64:
            return "d";
        case TyKind::I64:
        case TyKind::U64:
        case TyKind::Ptr:
        default:
            return "l";
    }
}

bool isFloatCls(const char* cls) { return cls[0] == 's' || cls[0] == 'd'; }
bool is32Cls(const char* cls) { return cls[0] == 'w'; }

std::string qbeStringLiteral(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || c == 0x7f) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\x%02x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::string fmtDouble(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.17g", v);
    std::string s(buf);
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
        s.find('E') == std::string::npos && s.find("inf") == std::string::npos &&
        s.find("nan") == std::string::npos) {
        s += ".0";
    }
    return s;
}

class QbeLowerer {
public:
    QbeLowerer(const MirModule& mod, FuncId entry) : mod_(mod), entry_(entry), tys_(&mod.types()) {}

    bool runGlobals(std::string& out, std::string& err) {
        try {
            const uint32_t nFuncs = static_cast<uint32_t>(mod_.funcs().size());
            wrappers_.clear();
            body_.clear();
            wrapped_.clear();
            dataDefs_.clear();
            strSyms_.clear();
            fnPrefix_.clear();
            for (uint32_t fi = 0; fi < nFuncs; ++fi) {
                const FuncDecl& fd = mod_.funcs()[fi];
                if (fd.is_builtin || fd.is_extern) continue;
                emitWrapper(fi, fd);
            }
            emitMainWrapper(nFuncs);
            std::ostringstream all;
            // qot_clo_fns：下标 = FuncId；未包装项 0。qotrt_clo_count 与表长一致。
            const uint32_t tableLen = nFuncs > 0 ? nFuncs : 1;
            std::string cloTbl = "export data $qot_clo_fns = align 8 { ";
            for (uint32_t i = 0; i < tableLen; ++i) {
                if (i) cloTbl += ", ";
                cloTbl += "l ";
                if (i < nFuncs && wrapped_.count(i))
                    cloTbl += "$qot_wrap" + std::to_string(i);
                else
                    cloTbl += "0";
            }
            cloTbl += " }\n";
            all << cloTbl;
            all << "export data $qotrt_clo_count = { w " << (nFuncs > 0 ? nFuncs : 0) << " }\n";
            const uint32_t nClasses = static_cast<uint32_t>(mod_.classes.size());
            const uint32_t typeBytes = (nClasses > 0 ? nClasses : 1) * 32;
            all << "export data $qotrt_types = align 8 { z " << typeBytes << " }\n";
            all << "export data $qotrt_ntypes = { w " << nClasses << " }\n";
            for (const auto& kv : dataDefs_) all << kv.second;
            out = all.str() + wrappers_ + body_;
            return true;
        } catch (const LowerFail& f) {
            err = f.msg;
            return false;
        }
    }

    // 单函数自包含 IL 片段：字符串 data 符号按 FuncId 前缀隔离，绝不跨函数碰撞。
    bool runFunctionFragment(const FuncDecl& fd, std::string& out, std::string& err) {
        try {
            fnPrefix_ = "_f" + std::to_string(fd.body.func.value != kInvalidId
                                                  ? fd.body.func.value : 0) + "_";
            fnDataDefs_.clear();
            strSyms_.clear();
            body_.clear();
            emitFunction(fd);
            std::string all;
            for (const auto& kv : fnDataDefs_) all += kv.second;
            out = all + body_;
            return true;
        } catch (const LowerFail& f) {
            err = f.msg;
            return false;
        }
    }

private:
    [[noreturn]] void fail(const std::string& msg) { throw LowerFail{msg}; }

    const FuncDecl& fd() const { return *curFd_; }
    const Body& body() const { return curFd_->body; }
    std::string tmp() { return "%t" + std::to_string(tmpN_++); }
    std::string lbl() { return "@L" + std::to_string(lblN_++); }

    std::string slotAddr(LocalId id) const { return "%slot" + std::to_string(id.value); }
    std::string blockLabel(BlockId id) const { return "@b" + std::to_string(id.value); }

    std::string stringSym(const std::string& s) {
        auto it = strSyms_.find(s);
        if (it != strSyms_.end()) return it->second;
        auto& defs = fnPrefix_.empty() ? dataDefs_ : fnDataDefs_;
        const std::string sym = "qstr" + fnPrefix_ + std::to_string(defs.size());
        defs[sym] = "data $" + sym + " = { b \"" + qbeStringLiteral(s) + "\", b 0 }\n";
        strSyms_.emplace(s, sym);
        return sym;
    }

    // place → 本地槽地址（仅无投影 Place 支持）
    Place requireBasePlace(Place p, const char* what) {
        if (!p.valid() || p.has_projections()) {
            fail(std::string("QBE lowering: ") + what + " 需要无投影的有效 Place（投影留待后续单元）");
        }
        if (p.local.index() >= body().locals.len())
            fail(std::string("QBE lowering: ") + what + " 的 local 越界");
        return p;
    }
    Ty tyOfLocal(LocalId id) const { return body().locals[id].ty; }

    std::string loadScalar(Place p) {
        const Ty t = tyOfLocal(p.local);
        const char* c = qcls(t);
        const std::string r = tmp();
        out_.push_back('\t');
        out_ += r + " =" + c + " load" + c + " " + slotAddr(p.local) + "\n";
        return r;
    }
    void storeScalar(Place p, const std::string& val) {
        const Ty t = tyOfLocal(p.local);
        const char* c = qcls(t);
        out_.push_back('\t');
        out_ += "store" + std::string(c) + " " + val + ", " + slotAddr(p.local) + "\n";
    }
    std::string scalarConst(Ty t, const ConstValue& cv) {
        const char* c = qcls(t);
        std::ostringstream s;
        if (isFloatCls(c)) {
            double v = (cv.kind == ConstKind::Float) ? cv.f : (double)cv.i;
            s << c << "_" << fmtDouble(v);
        } else if (c[0] == 'w') {
            s << (cv.kind == ConstKind::Bool ? (cv.b ? 1 : 0) : cv.i);
        } else {
            s << (cv.kind == ConstKind::Bool ? (cv.b ? 1 : 0) : cv.i);
        }
        return s.str();
    }

    void callVoid(const std::string& fn, const std::string& args) {
        out_.push_back('\t');
        out_ += "call $" + fn + "(" + args + ")\n";
    }
    std::string callRet(const char* cls, const std::string& fn, const std::string& args) {
        const std::string r = tmp();
        out_.push_back('\t');
        out_ += r + " =" + cls + " call $" + fn + "(" + args + ")\n";
        return r;
    }

    void emitConstToSlot(Place dst, const ConstValue& cv) {
        const Ty dt = tyOfLocal(dst.local);
        if (isAnyTy(dt)) {
            const std::string addr = slotAddr(dst.local);
            switch (cv.kind) {
                case ConstKind::Int: {
                    // 直接写 16B V16 槽（tag=11 VT_INT, u.i），免调用运行时
                    const std::string p8 = tmp();
                    out_ += "\tstorew 11, " + addr + "\n";
                    out_ += "\t" + p8 + " =l add " + addr + ", 8\n";
                    out_ += "\tstorel " + std::to_string((long long)cv.i) + ", " + p8 + "\n";
                    break;
                }
                case ConstKind::Float: {
                    const std::string p8 = tmp();
                    out_ += "\tstorew 3, " + addr + "\n";
                    out_ += "\t" + p8 + " =l add " + addr + ", 8\n";
                    out_ += "\tstored d_" + fmtDouble(cv.f) + ", " + p8 + "\n";
                    break;
                }
                case ConstKind::Bool: {
                    const std::string p8 = tmp();
                    out_ += "\tstorew 2, " + addr + "\n";
                    out_ += "\t" + p8 + " =l add " + addr + ", 8\n";
                    out_ += "\tstored d_" + std::string(cv.b ? "1.0" : "0.0") +
                            ", " + p8 + "\n";
                    break;
                }
                case ConstKind::Str: {
                    const std::string sym = stringSym(cv.s);
                    const std::string len = tmp();
                    out_ += "\t" + len + " =l copy " + std::to_string((long long)cv.s.size()) + "\n";
                    callVoid("qotmir_const_str", "l " + addr + ", l $" + sym + ", l " + len);
                    break;
                }
                case ConstKind::None:
                    callVoid("qotmir_const_null", "l " + addr);
                    break;
            }
            return;
        }
        const char* c = qcls(dt);
        if (c[0] == 'l') {
            const std::string r = tmp();
            out_ += "\t" + r + " =l copy " + scalarConst(dt, cv) + "\n";
            out_ += "\tstorel " + r + ", " + slotAddr(dst.local) + "\n";
        } else if (c[0] == 'w') {
            const std::string r = tmp();
            out_ += "\t" + r + " =w copy " + scalarConst(dt, cv) + "\n";
            out_ += "\tstorew " + r + ", " + slotAddr(dst.local) + "\n";
        } else if (c[0] == 's') {
            out_ += std::string("\tstores ") + scalarConst(dt, cv) + ", " + slotAddr(dst.local) + "\n";
        } else {
            out_ += std::string("\tstored ") + scalarConst(dt, cv) + ", " + slotAddr(dst.local) + "\n";
        }
    }

    void emitBlitSlotToSlot(Place src, Place dst) {
        out_ += "\tblit " + slotAddr(src.local) + ", " + slotAddr(dst.local) + ", 16\n";
    }

    const char* cmpInstr(int op, const char* cls, bool isUnsigned) {
        const bool w = cls[0] == 'w';
        if (cls[0] == 's' || cls[0] == 'd') {
            const bool s = cls[0] == 's';
            switch (op) {
                case MB_GT: return s ? "cgts" : "cgtd";
                case MB_LT: return s ? "clts" : "cltd";
                case MB_GE: return s ? "cges" : "cged";
                case MB_LE: return s ? "cles" : "cled";
                case MB_EQ: return s ? "ceqs" : "ceqd";
                case MB_NE: return s ? "cnes" : "cned";
                default: fail("QBE lowering: 未知比较运算");
            }
        }
        if (isUnsigned) {
            switch (op) {
                case MB_GT: return w ? "cugtw" : "cugtl";
                case MB_LT: return w ? "cultw" : "cultl";
                case MB_GE: return w ? "cugew" : "cugel";
                case MB_LE: return w ? "culew" : "culel";
                case MB_EQ: return w ? "ceqw" : "ceql";
                case MB_NE: return w ? "cnew" : "cnel";
                default: fail("QBE lowering: 未知比较运算");
            }
        }
        switch (op) {
            case MB_GT: return w ? "csgtw" : "csgtl";
            case MB_LT: return w ? "csltw" : "csltl";
            case MB_GE: return w ? "csgew" : "csgel";
            case MB_LE: return w ? "cslew" : "cslel";
            case MB_EQ: return w ? "ceqw" : "ceql";
            case MB_NE: return w ? "cnew" : "cnel";
            default: fail("QBE lowering: 未知比较运算");
        }
    }

    void emitAssign(const Statement& s);
    void emitBin(const Statement& s);
    void emitUn(const Statement& s);
    void emitCast(const Statement& s);
    void emitCallArgs(const Terminator& t);

    void emitStatement(const Statement& s) {
        const LowerHook hook = op_info(s.op).lowering;
        switch (hook) {
            case LowerHook::LH_emit_nop:
                return;
            case LowerHook::LH_emit_assign:
                emitAssign(s);
                return;
            case LowerHook::LH_call_retain:
                callVoid("qotmir_retain", "l " + slotAddr(requireBasePlace(s.place, "Retain").local));
                return;
            case LowerHook::LH_call_release:
                callVoid("qotmir_release", "l " + slotAddr(requireBasePlace(s.place, "Release").local));
                return;
            case LowerHook::LH_call_drop:
                callVoid("qotmir_drop", "l " + slotAddr(requireBasePlace(s.place, "Drop").local));
                return;
            case LowerHook::LH_call_trace:
                callVoid("qotmir_trace", "l " + slotAddr(requireBasePlace(s.place, "Trace").local));
                return;
            case LowerHook::LH_call_arena_push:
                callVoid("qotmir_arena_push", "");
                return;
            case LowerHook::LH_call_arena_reset:
                callVoid("qotmir_arena_reset", "");
                return;
            case LowerHook::LH_set_disc:
                fail("QBE lowering: SetDiscriminant 暂不支持（Round 2 子集无变体对象）");
            case LowerHook::LH_call_try_enter: {
                const Place dst = requireBasePlace(s.place, "TryEnter 命中槽");
                const std::string r = tmp();
                callVoid("qotmir_landing_prepare", "l %land" + std::to_string(s.disc));
                out_ += "\t" + r + " =w call $qotmir_try_enter(l %land" +
                        std::to_string(s.disc) + ")\n";
                callVoid("qotmir_landing_after_enter",
                         "l %land" + std::to_string(s.disc) + ", w " + r);
                storeScalar(dst, r);
                return;
            }
            case LowerHook::LH_call_try_leave:
                callVoid("qotmir_try_leave", "l %land" + std::to_string(s.disc));
                return;
            // 以下均为 rvalue/term 钩子，不应出现在语句位置；穷尽列出保证漏写即编译失败
            case LowerHook::LH_copy:
            case LowerHook::LH_move:
            case LowerHook::LH_const:
            case LowerHook::LH_bin:
            case LowerHook::LH_un:
            case LowerHook::LH_cast:
            case LowerHook::LH_aggregate:
            case LowerHook::LH_load:
            case LowerHook::LH_store:
            case LowerHook::LH_guard:
            case LowerHook::LH_thrown:
            case LowerHook::LH_jmp:
            case LowerHook::LH_switch:
            case LowerHook::LH_ret:
            case LowerHook::LH_call:
            case LowerHook::LH_drop_term:
            case LowerHook::LH_throw:
            case LowerHook::LH_unreachable:
                fail(std::string("QBE lowering: 语句位置出现非语句 Hook ") +
                     std::to_string(static_cast<int>(hook)));
            case LowerHook::Count:
                fail("QBE lowering: 非法 LowerHook");
        }
    }

    void emitTerminator(const Terminator& t);
    void emitFunction(const FuncDecl& fd);
    void emitWrapper(uint32_t fid, const FuncDecl& fd);
    void emitMainWrapper(uint32_t nFuncs);

    const MirModule& mod_;
    FuncId entry_;
    const TyInterner* tys_;
    const FuncDecl* curFd_ = nullptr;
    std::string wrappers_;
    std::unordered_map<uint32_t, bool> wrapped_;
    bool recurseGuard_ = false;
    std::string body_;
    std::string out_;
    std::string pendingChain_;
    std::unordered_map<std::string, std::string> dataDefs_;
    std::unordered_map<std::string, std::string> fnDataDefs_;
    std::string fnPrefix_;
    std::unordered_map<std::string, std::string> strSyms_;
    uint32_t tmpN_ = 0;
    uint32_t lblN_ = 0;
    uint32_t maxBuiltinArgs_ = 0;
    bool usesScratch_ = false;
};

void QbeLowerer::emitAssign(const Statement& s) {
    const Rvalue& rv = s.rvalue;
    const LowerHook hook = op_info(rv.op).lowering;
    switch (hook) {
        case LowerHook::LH_copy:
        case LowerHook::LH_move: {
            const Place dst = requireBasePlace(s.place, "Copy/Move 目标");
            const Place src = requireBasePlace(rv.a, "Copy/Move 源");
            const Ty dt = tyOfLocal(dst.local);
            const Ty st = tyOfLocal(src.local);
            if (isAnyTy(dt) != isAnyTy(st))
                fail("QBE lowering: Copy/Move 跨域（缺显式 Cast）");
            if (isAnyTy(dt)) {
                emitBlitSlotToSlot(src, dst);
            } else {
                const char* sc = qcls(st);
                const char* dc = qcls(dt);
                if (std::strcmp(sc, dc) != 0)
                    fail(std::string("QBE lowering: Copy/Move 标量宽度不一致 ") + sc + " -> " + dc);
                const std::string v = loadScalar(src);
                storeScalar(dst, v);
            }
            return;
        }
        case LowerHook::LH_const: {
            const Place dst = requireBasePlace(s.place, "Const 目标");
            if (!rv.constant.valid() || rv.constant.index() >= body().consts.len())
                fail("QBE lowering: Const 常量索引越界");
            emitConstToSlot(dst, body().consts[rv.constant]);
            return;
        }
        case LowerHook::LH_bin:
            emitBin(s);
            return;
        case LowerHook::LH_un:
            emitUn(s);
            return;
        case LowerHook::LH_cast:
            emitCast(s);
            return;
        case LowerHook::LH_thrown: {
            const Place dst = requireBasePlace(s.place, "Thrown 目标");
            callVoid("qotmir_thrown_get", "l " + slotAddr(dst.local));
            return;
        }
        case LowerHook::LH_guard: {
            const Place dst = requireBasePlace(s.place, "Guard 目标");
            const Place src = requireBasePlace(rv.a, "Guard 源");
            if (!isAnyTy(tyOfLocal(src.local)))
                fail("QBE lowering: Guard 源必须是 Any 槽");
            const std::string r = callRet(
                "w", "qotmir_guard_tag",
                "l " + slotAddr(src.local) + ", w " + std::to_string(rv.un_op));
            storeScalar(dst, r);
            return;
        }
        case LowerHook::LH_aggregate:
        case LowerHook::LH_load:
        case LowerHook::LH_store:
            fail(std::string("QBE lowering: rvalue ") + op_name(rv.op) + " 暂未在 Round 2 子集支持");
        // 非 rvalue hooks（不可能出现在这里）
        case LowerHook::LH_emit_nop:
        case LowerHook::LH_emit_assign:
        case LowerHook::LH_call_retain:
        case LowerHook::LH_call_release:
        case LowerHook::LH_call_drop:
        case LowerHook::LH_call_trace:
        case LowerHook::LH_call_arena_push:
        case LowerHook::LH_call_arena_reset:
        case LowerHook::LH_set_disc:
        case LowerHook::LH_call_try_enter:
        case LowerHook::LH_call_try_leave:
        case LowerHook::LH_jmp:
        case LowerHook::LH_switch:
        case LowerHook::LH_ret:
        case LowerHook::LH_call:
        case LowerHook::LH_drop_term:
        case LowerHook::LH_throw:
        case LowerHook::LH_unreachable:
        case LowerHook::Count:
            fail(std::string("QBE lowering: 赋值内出现非 rvalue Hook ") +
                 std::to_string(static_cast<int>(hook)));
    }
}

void QbeLowerer::emitBin(const Statement& s) {
    const Rvalue& rv = s.rvalue;
    const Place dst = requireBasePlace(s.place, "Bin 目标");
    const Place a = requireBasePlace(rv.a, "Bin 左操作数");
    const Place b = requireBasePlace(rv.b, "Bin 右操作数");
    const Ty dt = tyOfLocal(dst.local);
    const Ty at = tyOfLocal(a.local);
    const Ty bt = tyOfLocal(b.local);

    if (isAnyTy(dt)) {
        if (!isAnyTy(at) || !isAnyTy(bt))
            fail("QBE lowering: 动态 Bin 操作数必须为 Any（缺显式装箱）");
        const std::string opv = tmp();
        out_ += "\t" + opv + " =w copy " + std::to_string(rv.bin_op) + "\n";
        callVoid("qotmir_arith",
                 "w " + opv + ", l " + slotAddr(a.local) + ", l " + slotAddr(b.local) + ", l " +
                     slotAddr(dst.local));
        return;
    }
    if (isAnyTy(at) || isAnyTy(bt))
        fail("QBE lowering: 标量 Bin 操作数含 Any（R5：缺显式转换）");

    const int op = rv.bin_op;
    const char* ac = qcls(at);
    const char* bc = qcls(bt);
    if (op >= MB_GT && op <= MB_NE) {
        const char* cc = (std::strcmp(ac, bc) == 0) ? ac : (is32Cls(ac) ? bc : ac);
        if (std::strcmp(ac, bc) != 0)
            fail("QBE lowering: 比较操作数宽度不一致 dst=" + ty_to_string(dt) +
                 " a=" + ty_to_string(at) + " b=" + ty_to_string(bt));
        const bool uns = (at->kind == TyKind::U32 || at->kind == TyKind::U64);
        const char* ins = cmpInstr(op, cc, uns);
        const std::string va = loadScalar(a);
        const std::string vb = loadScalar(b);
        const std::string r = tmp();
        out_ += "\t" + r + " =w " + ins + " " + va + ", " + vb + "\n";
        storeScalar(dst, r);
        return;
    }
    if (op == MB_AND || op == MB_OR) {
        const std::string va = loadScalar(a);
        const std::string vb = loadScalar(b);
        const std::string r = tmp();
        out_ += "\t" + r + " =w " + (op == MB_AND ? "and" : "or") + " " + va + ", " + vb + "\n";
        storeScalar(dst, r);
        return;
    }
    if (op >= MB_BITAND && op <= MB_SHR) {
        if (std::strcmp(ac, bc) != 0) fail("QBE lowering: 位运算操作数宽度不一致");
        const std::string va = loadScalar(a);
        const std::string vb = loadScalar(b);
        const std::string r = tmp();
        const char* inst = "and";
        switch (op) {
            case MB_BITAND: inst = "and"; break;
            case MB_BITOR: inst = "or"; break;
            case MB_BITXOR: inst = "xor"; break;
            case MB_SHL: inst = "shl"; break;
            case MB_SHR: inst = (at->kind == TyKind::U32 || at->kind == TyKind::U64) ? "shr" : "sar"; break;
        }
        out_ += "\t" + r + " =" + std::string(ac) + " " + inst + " " + va + ", " + vb + "\n";
        storeScalar(dst, r);
        return;
    }
    if (isFloatCls(ac)) {
        if (std::strcmp(ac, bc) != 0) fail("QBE lowering: 浮点运算操作数宽度不一致");
        const std::string va = loadScalar(a);
        const std::string vb = loadScalar(b);
        const std::string r = tmp();
        if (op == MB_POW) {
            // 统一走 f64 幂函数
            std::string da = va, db = vb;
            if (ac[0] == 's') {
                const std::string ta = tmp(), tb = tmp();
                out_ += "\t" + ta + " =d exts " + va + "\n\t" + tb + " =d exts " + vb + "\n";
                da = ta;
                db = tb;
            }
            const std::string pr = callRet("d", "qotmir_pow_f64", "d " + da + ", d " + db);
            if (dt->kind == TyKind::F32) {
                const std::string tr = tmp();
                out_ += "\t" + tr + " =s truncd " + pr + "\n";
                storeScalar(dst, tr);
            } else if (dt->kind == TyKind::F64) {
                storeScalar(dst, pr);
            } else {
                const std::string iv = tmp();
                out_ += "\t" + iv + " =l dtosi " + pr + "\n";
                storeScalar(dst, iv);
            }
            return;
        }
        if (op == MB_MOD) fail("QBE lowering: 浮点 % 暂未支持（Round 2 子集）");
        const char* inst = "add";
        switch (op) {
            case MB_ADD: inst = "add"; break;
            case MB_SUB: inst = "sub"; break;
            case MB_MUL: inst = "mul"; break;
            case MB_DIV: inst = "div"; break;
            default: fail("QBE lowering: 未知浮点 Bin 运算");
        }
        out_ += "\t" + r + " =" + std::string(ac) + " " + inst + " " + va + ", " + vb + "\n";
        storeScalar(dst, r);
        return;
    }
    // 整数算术（checked / 除零统一走桥接函数，语义与直译器/旧运行时相同）
    if (std::strcmp(ac, bc) != 0) fail("QBE lowering: 整数运算操作数宽度不一致");
    const bool is64 = (at->kind == TyKind::I64 || at->kind == TyKind::U64);
    const bool uns = (at->kind == TyKind::U32 || at->kind == TyKind::U64);
    const std::string va = loadScalar(a);
    const std::string vb = loadScalar(b);
    const char* fn = nullptr;
    const char* rcls = is64 ? "l" : "w";
    switch (op) {
        case MB_ADD: fn = uns ? (is64 ? "qotmir_add_u64" : "qotmir_add_u32")
                              : (is64 ? "qotmir_add_i64" : "qotmir_add_i32"); break;
        case MB_SUB: fn = uns ? (is64 ? "qotmir_sub_u64" : "qotmir_sub_u32")
                              : (is64 ? "qotmir_sub_i64" : "qotmir_sub_i32"); break;
        case MB_MUL: fn = uns ? (is64 ? "qotmir_mul_u64" : "qotmir_mul_u32")
                              : (is64 ? "qotmir_mul_i64" : "qotmir_mul_i32"); break;
        case MB_MOD: fn = uns ? (is64 ? "qotmir_rem_u64" : "qotmir_rem_u32")
                              : (is64 ? "qotmir_rem_i64" : "qotmir_rem_i32"); break;
        case MB_IDIV: fn = uns ? (is64 ? "qotmir_idiv_u64" : "qotmir_idiv_u32")
                               : (is64 ? "qotmir_idiv_i64" : "qotmir_idiv_i32"); break;
        case MB_IMOD: fn = uns ? (is64 ? "qotmir_imod_u64" : "qotmir_imod_u32")
                               : (is64 ? "qotmir_imod_i64" : "qotmir_imod_i32"); break;
        case MB_DIV:
            fail("QBE lowering: 整数 / 已被 AST lowering 提升为 f64 除法");
        default:
            fail("QBE lowering: 未知整数 Bin 运算");
    }
    const std::string r = callRet(rcls, fn, std::string(rcls) + " " + va + ", " + rcls + " " + vb);
    storeScalar(dst, r);
}

void QbeLowerer::emitUn(const Statement& s) {
    const Rvalue& rv = s.rvalue;
    const Place dst = requireBasePlace(s.place, "Un 目标");
    const Place a = requireBasePlace(rv.a, "Un 操作数");
    const Ty dt = tyOfLocal(dst.local);
    const Ty at = tyOfLocal(a.local);
    if (isAnyTy(dt)) {
        if (!isAnyTy(at)) fail("QBE lowering: 动态 Un 操作数必须为 Any");
        const std::string opv = tmp();
        out_ += "\t" + opv + " =w copy " + std::to_string(rv.un_op) + "\n";
        callVoid("qotmir_unary", "w " + opv + ", l " + slotAddr(a.local) + ", l " + slotAddr(dst.local));
        return;
    }
    const int uop = rv.un_op;
    if (uop == MU_NOT) {
        const char* ac = qcls(at);
        const std::string va = loadScalar(a);
        const std::string r = tmp();
        if (ac[0] == 's' || ac[0] == 'd') {
            out_ += std::string("\t") + r + " =w " + (ac[0] == 's' ? "ceqs " : "ceqd ") + va +
                    ", " + ac[0] + "_0.0\n";
        } else if (ac[0] == 'w') {
            out_ += "\t" + r + " =w ceqw " + va + ", 0\n";
        } else {
            out_ += "\t" + r + " =w ceql " + va + ", 0\n";
        }
        storeScalar(dst, r);
        return;
    }
    if (uop == MU_BITNOT) {
        const char* ac = qcls(at);
        const std::string va = loadScalar(a);
        const std::string r = tmp();
        out_ += "\t" + r + " =" + std::string(ac) + " xor " + va + ", -1\n";
        storeScalar(dst, r);
        return;
    }
    if (uop == MU_NEG) {
        const char* ac = qcls(at);
        const char* dc = qcls(dt);
        const std::string va = loadScalar(a);
        if (isFloatCls(ac)) {
            const std::string r = tmp();
            out_ += "\t" + r + " =" + std::string(ac) + " neg " + va + "\n";
            storeScalar(dst, r);
            return;
        }
        const bool is64 = (at->kind == TyKind::I64 || at->kind == TyKind::U64);
        const bool uns = (at->kind == TyKind::U32 || at->kind == TyKind::U64);
        const std::string zero = tmp();
        out_ += std::string("\t") + zero + " =" + ac + " copy 0\n";
        const char* fn = uns ? (is64 ? "qotmir_sub_u64" : "qotmir_sub_u32")
                             : (is64 ? "qotmir_sub_i64" : "qotmir_sub_i32");
        const std::string r = callRet(dc, fn,
                                      std::string(dc) + " " + zero + ", " + dc + " " + va);
        storeScalar(dst, r);
        return;
    }
    fail("QBE lowering: 未知 Un 运算");
}

void QbeLowerer::emitCast(const Statement& s) {
    const Rvalue& rv = s.rvalue;
    const Place dst = requireBasePlace(s.place, "Cast 目标");
    const Place a = requireBasePlace(rv.a, "Cast 源");
    const Ty dt = tyOfLocal(dst.local);
    const Ty at = tyOfLocal(a.local);
    const int ck = rv.un_op;

    auto storeFrom = [&](const char* cls, const std::string& val) {
        if (std::strcmp(cls, qcls(dt)) == 0) {
            storeScalar(dst, val);
        } else {
            fail("QBE lowering: Cast 结果宽度与目标槽不一致");
        }
    };

    switch (ck) {
        case MC_I32_TO_I64: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =l extsw " + v + "\n";
            storeFrom("l", r);
            return;
        }
        case MC_U32_TO_I64:
        case MC_U32_TO_U64: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =l extuw " + v + "\n";
            storeFrom("l", r);
            return;
        }
        case MC_F32_TO_F64: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =d exts " + v + "\n";
            storeFrom("d", r);
            return;
        }
        case MC_I32_TO_F64:
        case MC_I32_TO_F32: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += std::string("\t") + r + " =" + qcls(dt) + " swtof " + v + "\n";
            storeFrom(qcls(dt), r);
            return;
        }
        case MC_U32_TO_F64: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =d uwtof " + v + "\n";
            storeFrom("d", r);
            return;
        }
        case MC_I64_TO_F64: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =d sltof " + v + "\n";
            storeFrom("d", r);
            return;
        }
        case MC_U64_TO_F64: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =d ultof " + v + "\n";
            storeFrom("d", r);
            return;
        }
        case MC_F64_TO_I64: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =l dtosi " + v + "\n";
            storeFrom("l", r);
            return;
        }
        case MC_F64_TO_I32: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =w dtosi " + v + "\n";
            storeFrom("w", r);
            return;
        }
        case MC_I64_TO_I32:
        case MC_I64_TO_U32: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =w copy " + v + "\n";
            storeFrom("w", r);
            return;
        }
        case MC_I32_TO_U32: {
            const std::string v = loadScalar(a);
            storeFrom("w", v);
            return;
        }
        case MC_I64_TO_U64:
        case MC_U64_TO_I64: {
            const std::string v = loadScalar(a);
            storeFrom("l", v);
            return;
        }
        case MC_F64_TO_F32: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =s truncd " + v + "\n";
            storeFrom("s", r);
            return;
        }
        case MC_I64_TO_F32: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =s sltof " + v + "\n";
            storeFrom("s", r);
            return;
        }
        case MC_BOOL_TO_I64: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            out_ += "\t" + r + " =l extuw " + v + "\n";
            storeFrom("l", r);
            return;
        }
        case MC_I64_TO_BOOL: {
            const std::string v = loadScalar(a);
            const std::string r = tmp();
            const char* ac = qcls(at);
            if (ac[0] == 's' || ac[0] == 'd') {
                out_ += std::string("\t") + r + " =w " + (ac[0] == 's' ? "cnes " : "cned ") + v +
                        ", " + ac[0] + "_0.0\n";
            } else if (ac[0] == 'w') {
                out_ += "\t" + r + " =w cnew " + v + ", 0\n";
            } else {
                out_ += "\t" + r + " =w cnel " + v + ", 0\n";
            }
            storeFrom("w", r);
            return;
        }
        case MC_ANY_TO_I64:
        case MC_ANY_TO_U64: {
            if (!isAnyTy(at)) fail("QBE lowering: ANY_TO_I64 源不是 Any");
            const std::string r = callRet("l", "qotmir_to_i64", "l " + slotAddr(a.local));
            storeFrom("l", r);
            return;
        }
        case MC_ANY_TO_I32:
        case MC_ANY_TO_U64 + 100:  // unreachable placeholder guard
            if (ck == MC_ANY_TO_I32) {
                if (!isAnyTy(at)) fail("QBE lowering: ANY_TO_I32 源不是 Any");
                const std::string r = callRet("l", "qotmir_to_i64", "l " + slotAddr(a.local));
                const std::string w = tmp();
                out_ += "\t" + w + " =w copy " + r + "\n";
                storeFrom("w", w);
                return;
            }
            fail("QBE lowering: 非法 Cast");
        case MC_ANY_TO_F64: {
            if (!isAnyTy(at)) fail("QBE lowering: ANY_TO_F64 源不是 Any");
            const std::string r = callRet("d", "qotmir_to_f64", "l " + slotAddr(a.local));
            storeFrom("d", r);
            return;
        }
        case MC_ANY_TO_F32: {
            if (!isAnyTy(at)) fail("QBE lowering: ANY_TO_F32 源不是 Any");
            const std::string r = callRet("d", "qotmir_to_f64", "l " + slotAddr(a.local));
            const std::string s = tmp();
            out_ += "\t" + s + " =s truncd " + r + "\n";
            storeFrom("s", s);
            return;
        }
        case MC_ANY_TO_BOOL: {
            if (!isAnyTy(at)) fail("QBE lowering: ANY_TO_BOOL 源不是 Any");
            const std::string r = callRet("w", "qotmir_truthy", "l " + slotAddr(a.local));
            storeFrom("w", r);
            return;
        }
        case MC_ANY_TO_ANY: {
            if (!isAnyTy(at)) fail("QBE lowering: ANY_TO_ANY 源不是 Any");
            emitBlitSlotToSlot(a, dst);
            return;
        }
        case MC_I64_TO_ANY:
        case MC_I32_TO_ANY:
        case MC_U64_TO_ANY:
        case MC_U32_TO_ANY: {
            if (isAnyTy(at)) fail("QBE lowering: 标量->any Cast 源不能是 Any");
            const std::string v = loadScalar(a);
            std::string lv = v;
            const char* ac = qcls(at);
            if (ac[0] == 'w') {
                const std::string ex = tmp();
                if (at->kind == TyKind::U32)
                    out_ += "\t" + ex + " =l extuw " + v + "\n";
                else
                    out_ += "\t" + ex + " =l extsw " + v + "\n";
                lv = ex;
            }
            {
                const std::string addr = slotAddr(dst.local), p8 = tmp();
                out_ += "\tstorew 11, " + addr + "\n";
                out_ += "\t" + p8 + " =l add " + addr + ", 8\n";
                out_ += "\tstorel " + lv + ", " + p8 + "\n";
            }
            return;
        }
        case MC_F64_TO_ANY:
        case MC_F32_TO_ANY: {
            if (isAnyTy(at)) fail("QBE lowering: 浮点->any Cast 源不能是 Any");
            const std::string v = loadScalar(a);
            std::string dv = v;
            if (at->kind == TyKind::F32) {
                const std::string ex = tmp();
                out_ += "\t" + ex + " =d exts " + v + "\n";
                dv = ex;
            }
            {
                const std::string addr = slotAddr(dst.local), p8 = tmp();
                out_ += "\tstorew 3, " + addr + "\n";
                out_ += "\t" + p8 + " =l add " + addr + ", 8\n";
                out_ += "\tstored " + dv + ", " + p8 + "\n";
            }
            return;
        }
        case MC_BOOL_TO_ANY: {
            if (isAnyTy(at)) fail("QBE lowering: bool->any Cast 源不能是 Any");
            const std::string v = loadScalar(a);
            const std::string lv = tmp(), dv = tmp();
            out_ += "\t" + lv + " =l extsw " + v + "\n";
            out_ += "\t" + dv + " =d swtof " + lv + "\n";
            const std::string addr = slotAddr(dst.local), p8 = tmp();
            out_ += "\tstorew 2, " + addr + "\n";
            out_ += "\t" + p8 + " =l add " + addr + ", 8\n";
            out_ += "\tstored " + dv + ", " + p8 + "\n";
            return;
        }
        case MC_NONE:
            fail("QBE lowering: Cast 缺少 cast kind");
        default:
            fail("QBE lowering: 未支持的 Cast 种类 " + std::to_string(ck));
    }
}

void QbeLowerer::emitTerminator(const Terminator& t) {
    const LowerHook hook = op_info(t.op).lowering;
    switch (hook) {
        case LowerHook::LH_jmp: {
            out_ += "\tjmp " + blockLabel(t.target) + "\n";
            return;
        }
        case LowerHook::LH_switch: {
            const Place p = requireBasePlace(t.place, "SwitchInt 条件");
            const Ty pt = tyOfLocal(p.local);
            const bool anyCond = isAnyTy(pt);
            const char* cls = anyCond ? "w" : qcls(pt);
            std::string val;
            if (anyCond) {
                val = callRet("w", "qotmir_truthy", "l " + slotAddr(p.local));
            } else {
                val = loadScalar(p);
            }
            auto caseVal = [&](ConstId cid) -> std::string {
                if (!cid.valid() || cid.index() >= body().consts.len())
                    fail("QBE lowering: SwitchInt case 常量无效");
                const ConstValue& cv = body().consts[cid];
                if (anyCond || pt->kind == TyKind::Bool) {
                    return std::to_string(cv.kind == ConstKind::Bool ? (cv.b ? 1 : 0)
                                                                     : (cv.i != 0 ? 1 : 0));
                }
                return scalarConst(pt, cv);
            };
            const uint32_t n = t.cases_n;
            if (n == 0) {
                out_ += "\tjmp " + blockLabel(t.otherwise) + "\n";
                return;
            }
            if (cls[0] == 'd' || cls[0] == 's')
                fail("QBE lowering: SwitchInt 不支持浮点条件");
            const char* ceq = cls[0] == 'w' ? "ceqw" : "ceql";
            // 生成 case 比较链；n>1 时后续比较放到紧随本块的链式块里
            std::string curBlockOut;
            std::string chain;
            std::string curLabel;
            for (uint32_t i = 0; i < n; ++i) {
                const SwitchCase& sc = body().switch_cases[t.cases_off + i];
                const std::string cv = caseVal(sc.value);
                const std::string cond = tmp();
                std::string& dst = (i == 0) ? out_ : chain;
                if (i > 0) dst += "\n" + curLabel + "\n";
                dst += std::string("\t") + cond + " =w " + ceq + " " + val + ", " + cv + "\n";
                if (i + 1 < n) {
                    curLabel = lbl();
                    dst += "\tjnz " + cond + ", " + blockLabel(sc.target) + ", " + curLabel + "\n";
                } else {
                    dst += "\tjnz " + cond + ", " + blockLabel(sc.target) + ", " +
                           blockLabel(t.otherwise) + "\n";
                }
            }
            if (!chain.empty()) pendingChain_ += chain;
            return;
        }
        case LowerHook::LH_ret: {
            if (recurseGuard_) callVoid("qotmir_depth_leave", "");
            const Ty rt = fd().sig.ret ? fd().sig.ret : tys_->none();
            if (rt && rt->kind == TyKind::None) {
                out_ += "\tret\n";
                return;
            }
            if (isAnyTy(rt)) {
                Place src = t.place.valid() ? requireBasePlace(t.place, "Return 值")
                                            : Place::of(LocalId(0));
                out_ += "\tblit " + slotAddr(src.local) + ", %retp, 16\n";
                out_ += "\tret\n";
                return;
            }
            if (!t.place.valid()) {
                // 无返回值槽的标量函数（不应出现；补零返回）
                const char* c = qcls(rt);
                const std::string z = tmp();
                out_ += std::string("\t") + z + " =" + c + " copy " +
                        (isFloatCls(c) ? (c[0] == 's' ? "s_0.0" : "d_0.0") : "0") + "\n";
                out_ += "\tret " + z + "\n";
                return;
            }
            const Place src = requireBasePlace(t.place, "Return 值");
            const std::string v = loadScalar(src);
            out_ += "\tret " + v + "\n";
            return;
        }
        case LowerHook::LH_call: {
            if (!t.callee.valid() || t.callee.index() >= mod_.count())
                fail("QBE lowering: Call 缺少有效 callee");
            const FuncDecl& callee = mod_.func(t.callee);
            const uint32_t argc = t.operands.n;
            if (callee.is_builtin) {
                // 参数拷进 argbuf（16 字节/参）
                std::string argsList;
                if (argc > 0) {
                    for (uint32_t i = 0; i < argc; ++i) {
                        const uint32_t idx = t.operands.off + i;
                        if (idx >= body().operand_pool.size())
                            fail("QBE lowering: Call 操作数池越界");
                        const Place ap = requireBasePlace(body().operand_pool[idx], "Call 实参");
                        if (!isAnyTy(tyOfLocal(ap.local)))
                            fail("QBE lowering: 内建实参必须装箱为 Any");
                        const std::string dstAddr = tmp();
                        if (i == 0) {
                            out_ += "\t" + dstAddr + " =l copy %argbuf\n";
                        } else {
                            out_ += "\t" + dstAddr + " =l add %argbuf, " +
                                    std::to_string(i * 16) + "\n";
                        }
                        out_ += "\tblit " + slotAddr(ap.local) + ", " + dstAddr + ", 16\n";
                    }
                }
                std::string outAddr = "%scratch";
                if (t.place.valid()) {
                    const Place dp = requireBasePlace(t.place, "Call 结果");
                    outAddr = slotAddr(dp.local);
                } else {
                    usesScratch_ = true;
                }
                if (usesScratch_) {
                    // scratch 已在 prologue 分配
                }
                if (callee.builtin_id == QMIR_BI_BY_NAME && callee.builtin_name_id >= 0) {
                    const std::string idv = tmp();
                    out_ += "\t" + idv + " =w copy " +
                            std::to_string(callee.builtin_name_id) + "\n";
                    callVoid("qotmir_builtin_by_id",
                             "w " + idv + ", l " + outAddr + ", l " +
                                 std::string(argc > 0 ? "%argbuf" : "0") + ", w " +
                                 std::to_string(argc));
                } else if (callee.builtin_id == QMIR_BI_BY_NAME) {
                    const std::string nm = callee.name.rfind("builtin:", 0) == 0
                                               ? callee.name.substr(8) : callee.name;
                    const std::string sym = stringSym(nm);
                    callVoid("qotmir_builtin_by_name",
                             "l $" + sym + ", l " + outAddr + ", l " +
                                 std::string(argc > 0 ? "%argbuf" : "0") + ", w " +
                                 std::to_string(argc));
                } else {
                    const std::string idv = tmp();
                    out_ += "\t" + idv + " =w copy " + std::to_string(callee.builtin_id) + "\n";
                    std::string argList = "w " + idv + ", l " + outAddr + ", l ";
                    argList += std::string(argc > 0 ? "%argbuf" : "0") + ", w " +
                               std::to_string(argc);
                    callVoid("qotmir_builtin", argList);
                }
                out_ += "\tjmp " + blockLabel(t.target) + "\n";
                return;
            }
            if (callee.is_extern) fail("QBE lowering: 外部 C 函数调用暂不支持: " + callee.name);
            if (argc != callee.sig.params.size())
                fail("QBE lowering: 调用 " + callee.name + " 实参数量不匹配");
            // 组装 QBE 调用参数
            std::vector<std::string> qargs;
            const Ty retTy = callee.sig.ret ? callee.sig.ret : tys_->none();
            std::string dstAddr;
            if (isAnyTy(retTy)) {
                if (t.place.valid()) {
                    const Place dp = requireBasePlace(t.place, "Call 结果");
                    dstAddr = slotAddr(dp.local);
                } else {
                    usesScratch_ = true;
                    dstAddr = "%scratch";
                }
                qargs.push_back("l " + dstAddr);
            }
            for (uint32_t i = 0; i < argc; ++i) {
                const uint32_t idx = t.operands.off + i;
                if (idx >= body().operand_pool.size())
                    fail("QBE lowering: Call 操作数池越界");
                const Place ap = requireBasePlace(body().operand_pool[idx], "Call 实参");
                const Ty want = callee.sig.params[i];
                const Ty have = tyOfLocal(ap.local);
                if (isAnyTy(want)) {
                    if (!isAnyTy(have))
                        fail("QBE lowering: 调用 " + callee.name + " 的 Any 形参收到未装箱实参");
                    qargs.push_back("l " + slotAddr(ap.local));
                } else {
                    if (isAnyTy(have))
                        fail("QBE lowering: 调用 " + callee.name + " 的标量形参收到 Any 实参");
                    const char* wc = qcls(want);
                    if (std::strcmp(wc, qcls(have)) != 0)
                        fail("QBE lowering: 调用 " + callee.name + " 形参/实参宽度不一致");
                    const std::string v = loadScalar(ap);
                    qargs.push_back(std::string(wc) + " " + v);
                }
            }
            std::string argStr;
            for (size_t i = 0; i < qargs.size(); ++i) {
                if (i) argStr += ", ";
                argStr += qargs[i];
            }
            const std::string cname = "$qot_f" + std::to_string(t.callee.value);
            if (retTy->kind == TyKind::None || isAnyTy(retTy)) {
                callVoid(cname.substr(1), argStr);  // callVoid adds '$'? no: callVoid adds "$"
                out_ += "\tjmp " + blockLabel(t.target) + "\n";
                return;
            }
            const char* rc = qcls(retTy);
            const std::string r = tmp();
            out_.push_back('\t');
            out_ += r + " =" + rc + " call " + cname + "(" + argStr + ")\n";
            if (t.place.valid()) {
                const Place dp = requireBasePlace(t.place, "Call 结果");
                const char* dc = qcls(tyOfLocal(dp.local));
                if (std::strcmp(rc, dc) != 0)
                    fail("QBE lowering: Call 返回宽度与目标槽不一致");
                storeScalar(dp, r);
            }
            out_ += "\tjmp " + blockLabel(t.target) + "\n";
            return;
        }
        case LowerHook::LH_drop_term: {
            const Place p = requireBasePlace(t.place, "DropTerm");
            callVoid("qotmir_drop", "l " + slotAddr(p.local));
            out_ += "\tjmp " + blockLabel(t.target) + "\n";
            return;
        }
        case LowerHook::LH_throw: {
            if (recurseGuard_) callVoid("qotmir_depth_leave", "");
            if (t.place.valid()) {
                callVoid("qotmir_throw", "l " + slotAddr(requireBasePlace(t.place, "Throw 值").local));
            } else {
                callVoid("qotmir_rethrow", "");
            }
            out_ += "\thlt\n";
            return;
        }
        case LowerHook::LH_unreachable: {
            out_ += "\thlt\n";
            return;
        }
        // 非终结符 hooks（穷尽列表）
        case LowerHook::LH_emit_nop:
        case LowerHook::LH_emit_assign:
        case LowerHook::LH_call_retain:
        case LowerHook::LH_call_release:
        case LowerHook::LH_call_drop:
        case LowerHook::LH_call_trace:
        case LowerHook::LH_call_arena_push:
        case LowerHook::LH_call_arena_reset:
        case LowerHook::LH_set_disc:
        case LowerHook::LH_call_try_enter:
        case LowerHook::LH_call_try_leave:
        case LowerHook::LH_copy:
        case LowerHook::LH_move:
        case LowerHook::LH_const:
        case LowerHook::LH_bin:
        case LowerHook::LH_un:
        case LowerHook::LH_cast:
        case LowerHook::LH_aggregate:
        case LowerHook::LH_load:
        case LowerHook::LH_store:
        case LowerHook::LH_guard:
        case LowerHook::LH_thrown:
        case LowerHook::Count:
            fail("QBE lowering: 终结符位置出现非法 Hook");
    }
}

void QbeLowerer::emitFunction(const FuncDecl& fd) {
    curFd_ = &fd;
    const Body& b = fd.body;
    out_.clear();
    pendingChain_.clear();
    tmpN_ = 0;
    lblN_ = 0;
    maxBuiltinArgs_ = 0;
    usesScratch_ = false;
    recurseGuard_ = false;

    // 预扫描：内建调用的最大实参数（决定 argbuf 大小）/是否需 scratch 输出槽
    for (uint32_t bi = 0; bi < b.blocks.len(); ++bi) {
        const BlockData& blk = b.blocks[BlockId(bi)];
        if (blk.terminator.op != Op::Call) continue;
        if (!blk.terminator.callee.valid() || blk.terminator.callee.index() >= mod_.count())
            continue;
        const FuncDecl& c = mod_.func(blk.terminator.callee);
        if (blk.terminator.callee.value == fd.body.func.value) recurseGuard_ = true;
        if (c.is_builtin) {
            maxBuiltinArgs_ = std::max(maxBuiltinArgs_, blk.terminator.operands.n);
            if (!blk.terminator.place.valid()) usesScratch_ = true;
        } else if (!c.is_extern) {
            const Ty rt = c.sig.ret ? c.sig.ret : tys_->none();
            if (isAnyTy(rt) && !blk.terminator.place.valid()) usesScratch_ = true;
        }
    }

    const Ty retTy = fd.sig.ret ? fd.sig.ret : tys_->none();
    const bool retAny = isAnyTy(retTy);
    const bool retNone = retTy && retTy->kind == TyKind::None;
    std::string sig;
    if (!retNone) sig += std::string(" ") + qcls(retTy);  // function <ret> $name
    // 参数表
    std::vector<std::string> params;
    if (retAny) params.push_back("l %retp");
    for (size_t i = 0; i < fd.sig.params.size(); ++i) {
        const Ty pt = fd.sig.params[i];
        if (isAnyTy(pt)) params.push_back("l %ap" + std::to_string(i));
        else params.push_back(std::string(qcls(pt)) + " %p" + std::to_string(i));
    }
    std::string pstr;
    for (size_t i = 0; i < params.size(); ++i) {
        if (i) pstr += ", ";
        pstr += params[i];
    }
    // 入口块先发所有 alloc
    std::string entry;
    entry += "@b0\n";
    for (uint32_t i = 0; i < b.locals.len(); ++i) {
        const Ty t = b.locals[LocalId(i)].ty;
        // QBE alloc 的第二个操作数是字节数（不是个数）
        entry += "\t%slot" + std::to_string(i) + " =l alloc8 " + (isAnyTy(t) ? "16" : "8") + "\n";
    }
    if (maxBuiltinArgs_ > 0) {
        entry += "\t%argbuf =l alloc8 " + std::to_string(maxBuiltinArgs_ * 16) + "\n";
    }
    if (usesScratch_) entry += "\t%scratch =l alloc8 16\n";
    uint32_t nland = 0;
    for (uint32_t bi = 0; bi < b.blocks.len(); ++bi) {
        for (const Statement& s : b.blocks[BlockId(bi)].statements) {
            if (s.op == Op::TryEnter || s.op == Op::TryLeave)
                nland = std::max(nland, s.disc + 1);
        }
    }
    for (uint32_t k = 0; k < nland; ++k)
        entry += "\t%land" + std::to_string(k) + " =l alloc8 280\n";
    // 参数拷入局部槽
    for (size_t i = 0; i < fd.sig.params.size(); ++i) {
        const Ty pt = fd.sig.params[i];
        const std::string slot = "%slot" + std::to_string(1 + i);
        if (isAnyTy(pt)) {
            entry += "\tblit %ap" + std::to_string(i) + ", " + slot + ", 16\n";
        } else {
            const char* c = qcls(pt);
            entry += std::string("\tstore") + c + " %p" + std::to_string(i) + ", " + slot + "\n";
        }
    }
    if (recurseGuard_) entry += "\tcall $qotmir_depth_enter()\n";

    // 按 RPO 序遍历块
    std::vector<BlockId> rpo = compute_rpo(b);
    std::string blocks;
    for (size_t ri = 0; ri < rpo.size(); ++ri) {
        const BlockId bid = rpo[ri];
        const BlockData& blk = b.blocks[bid];
        if (ri == 0) {
            blocks += entry;
        } else {
            blocks += blockLabel(bid) + "\n";
        }
        out_.clear();
        for (const Statement& s : blk.statements) emitStatement(s);
        emitTerminator(blk.terminator);
        blocks += out_;
        if (!pendingChain_.empty()) {
            blocks += pendingChain_;
            pendingChain_.clear();
        }
    }

    body_ += "function" + sig + " $qot_f" + std::to_string(fd.body.func.value != kInvalidId
                                                             ? fd.body.func.value
                                                             : 0) +
             "(" + pstr + ") {\n" + blocks + "}\n\n";
    curFd_ = nullptr;
}

void QbeLowerer::emitWrapper(uint32_t fid, const FuncDecl& fd) {
    if (fid == entry_.value) return;
    const Ty retTy = fd.sig.ret ? fd.sig.ret : tys_->none();
    if (!isAnyTy(retTy) && retTy->kind != TyKind::None) return;
    const uint32_t nUser = fd.user_params;
    for (uint32_t i = 0; i < nUser; ++i) {
        if (i >= fd.sig.params.size()) return;
        if (!isAnyTy(fd.sig.params[i])) return;
    }
    const bool retAny = isAnyTy(retTy);
    const bool sugar = fd.param_required >= 0 || fd.param_rest_idx >= 0;
    std::string g;
    g += "function $qot_wrap" + std::to_string(fid) +
         "(l %wret, l %wargs, w %wargc, w %wdepth, l %wenv) {\n@start\n";
    const uint32_t total = nUser + 2;
    for (uint32_t i = 0; i < total; ++i)
        g += "\t%ws" + std::to_string(i) + " =l alloc8 16\n";
    for (uint32_t i = 0; i < nUser; ++i) {
        if (sugar && fd.param_rest_idx >= 0 && static_cast<int32_t>(i) == fd.param_rest_idx) {
            g += "\tcall $qotmir_pack_rest(l %ws" + std::to_string(i) +
                 ", l %wargs, w " + std::to_string(i) + ", w %wargc)\n";
            continue;
        }
        const int missing =
            (sugar && fd.param_required >= 0 && static_cast<int32_t>(i) >= fd.param_required)
                ? 1 : 0;
        g += "\tcall $qotmir_arg_copy_retain(l %ws" + std::to_string(i) +
             ", l %wargs, w %wargc, w " + std::to_string(i) + ", w " +
             std::to_string(missing) + ")\n";
    }
    g += "\tcall $qotmir_root_env_retain(l %ws" + std::to_string(nUser) + ")\n";
    g += "\tcall $qotmir_env_from_raw_retain(l %ws" + std::to_string(nUser + 1) +
         ", l %wenv)\n";
    g += "\tcall $qotmir_depth_enter()\n";
    g += "\tcall $qot_f" + std::to_string(fid) + "(";
    bool first = true;
    if (retAny) {
        g += "l %wret";
        first = false;
    }
    for (uint32_t i = 0; i < total; ++i) {
        if (!first) g += ", ";
        first = false;
        g += "l %ws" + std::to_string(i);
    }
    g += ")\n";
    if (!retAny) g += "\tcall $qotmir_const_null(l %wret)\n";
    g += "\tcall $qotmir_depth_leave()\n";
    g += "\tret\n}\n\n";
    wrappers_ += g;
    wrapped_[fid] = true;
}

void QbeLowerer::emitMainWrapper(uint32_t nFuncs) {
    (void)nFuncs;
    const uint32_t eid = entry_.valid() ? entry_.value : 0;
    std::string s;
    // 生成程序侧运行时初始化入口（与旧 C++/native 后端 main 同序）
    s += "function $qotrt_init_consts() {\n@start\n\tret\n}\n";
    s += "export function w $main(w %argc, l %argv) {\n@start\n";
    s += "\tcall $qotrt_init_args(w %argc, l %argv)\n";
    s += "\tcall $qotrt_init_limits()\n";
    s += "\tcall $qotrt_init_consts()\n";
    // 类元数据注册（QTypeDesc 名称/字段偏移/方法包装函数下标）
    const uint32_t nfids = static_cast<uint32_t>(mod_.field_names.size());
    const uint32_t nmids = static_cast<uint32_t>(mod_.method_names.size());
    for (uint32_t tid = 0; tid < static_cast<uint32_t>(mod_.classes.size()); ++tid) {
        const ClassMeta& cm = mod_.classes[tid];
        const std::string nameSym = stringSym(cm.name);
        std::string foffArg = "l 0";
        if (nfids > 0) {
            std::vector<uint32_t> vals(nfids, 0xFFFFFFFFu);
            for (size_t j = 0; j < cm.fields.size(); ++j) {
                const int32_t fid = mod_.field_id(cm.fields[j]);
                if (fid >= 0 && static_cast<uint32_t>(fid) < nfids)
                    vals[static_cast<size_t>(fid)] = static_cast<uint32_t>(j);
            }
            const std::string sym = "qcfoff" + std::to_string(tid);
            std::string def = "data $" + sym + " = align 4 { ";
            for (uint32_t k = 0; k < nfids; ++k) {
                if (k) def += ", ";
                def += "w " + std::to_string(vals[k]);
            }
            def += " }\n";
            dataDefs_[sym] = def;
            foffArg = "l $" + sym;
        }
        std::string mfnsArg = "l 0";
        if (nmids > 0) {
            std::vector<uint32_t> vals(nmids, 0xFFFFFFFFu);
            for (const auto& mn : cm.methods) {
                const int32_t mid = mod_.method_id(mn.first);
                if (mid >= 0 && static_cast<uint32_t>(mid) < nmids)
                    vals[static_cast<size_t>(mid)] = static_cast<uint32_t>(mn.second.value);
            }
            const std::string sym = "qcmfns" + std::to_string(tid);
            std::string def = "data $" + sym + " = align 4 { ";
            for (uint32_t k = 0; k < nmids; ++k) {
                if (k) def += ", ";
                def += "w " + std::to_string(vals[k]);
            }
            def += " }\n";
            dataDefs_[sym] = def;
            mfnsArg = "l $" + sym;
        }
        s += "\tcall $qotmir_register_class(w " + std::to_string(tid) + ", l $" + nameSym +
             ", w " + std::to_string(cm.fields.size()) + ", w " + std::to_string(nfids) + ", " +
             foffArg + ", w " + std::to_string(nmids) + ", " + mfnsArg + ")\n";
    }
    // 根全局 Env + main(genv, cenv)
    s += "\t%rgenv =l alloc8 16\n";
    s += "\t%rcenv =l alloc8 16\n";
    s += "\tcall $qotmir_const_null(l %rcenv)\n";
    s += "\tcall $qotmir_root_env_create(l %rgenv, w " +
         std::to_string(mod_.global_count) + ")\n";
    s += "\tcall $qot_f" + std::to_string(eid) + "(l %rgenv, l %rcenv)\n";
    s += "\tcall $qotmir_root_env_clear()\n";
    s += "\t%zret =w copy 0\n\tret %zret\n}\n";
    body_ += s;
}

}  // namespace

QbeLowerResult mirToQbeIl(const MirModule& module, FuncId entry) {
    QbeLowerResult res;
    QbeLowerer lw(module, entry);
    std::string globals;
    if (!lw.runGlobals(globals, res.error)) {
        res.ok = false;
        return res;
    }
    res.il = globals;
    for (const FuncDecl& fd : module.funcs()) {
        if (fd.is_builtin || fd.is_extern) continue;
        std::string frag;
        if (!lw.runFunctionFragment(fd, frag, res.error)) {
            res.ok = false;
            return res;
        }
        res.il += frag;
    }
    res.ok = true;
    return res;
}

bool qbeLowerFunctionFragment(const MirModule& module, const FuncDecl& fd,
                              std::string& outIl, std::string& err) {
    QbeLowerer lw(module, module.entry_id());
    return lw.runFunctionFragment(fd, outIl, err);
}

bool qbeLowerGlobals(const MirModule& module, FuncId entry,
                     std::string& outIl, std::string& err) {
    QbeLowerer lw(module, entry);
    return lw.runGlobals(outIl, err);
}

const char* qbeNativeTarget() {
#ifdef _WIN32
    return "amd64_win";
#else
    return "amd64_sysv";
#endif
}

// QBE 1.3 库内部使用全局 Target/PHeap/异常 longjmp 状态，非线程安全；
// 函数级并发编译时由本互斥量串行化 qbe_compile_mem 调用（MIR pass 与 lowering 仍并行）。
std::mutex g_qbeCompileMutex;

QbeCompileResult qbeCompileIl(const std::string& il, const std::string& target) {
    std::lock_guard<std::mutex> lk(g_qbeCompileMutex);
    QbeCompileResult res;
    char* asmtext = nullptr;
    size_t len = 0;
    char errbuf[1024];
    errbuf[0] = 0;
    const int rc = qbe_compile_mem(il.data(), il.size(), target.c_str(), &asmtext, &len,
                                   errbuf, sizeof errbuf);
    if (rc != 0 || asmtext == nullptr) {
        res.ok = false;
        res.error = errbuf[0] ? std::string(errbuf) : std::string("qbe compile failed");
        if (asmtext) qbe_free(asmtext);
        return res;
    }
    res.asm_text.assign(asmtext, len);
    qbe_free(asmtext);
    res.ok = true;
    return res;
}

}  // namespace qotc
