#include "qot/mir_interp.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace qotc {
namespace {

struct Val {
    QotMirV16 any{};
    int64_t i = 0;
    uint64_t u = 0;
    double f = 0.0;
    int b = 0;
    uint64_t ptr = 0;
};

struct RuntimeError {
    std::string msg;
};

// 直译器的异常载体：宿主 C++ 栈展开用于解释执行同一份 MIR 的
// TryEnter/TryLeave/Throw/Thrown 指令（与 QBE 侧的 qot_sjmp 互为同语义宿主实现）。
struct MirThrown {
    QotMirV16 val{};
};

const char* kindName(Ty t) { return t ? ty_kind_name(t->kind) : "null"; }

bool is_any(Ty t) { return t && (t->kind == TyKind::Any || t->kind == TyKind::Top); }
bool is_i32(Ty t) { return t && (t->kind == TyKind::I32); }
bool is_u32(Ty t) { return t && (t->kind == TyKind::U32); }
bool is_i64(Ty t) { return t && (t->kind == TyKind::I64); }
bool is_u64(Ty t) { return t && (t->kind == TyKind::U64); }
bool is_f32(Ty t) { return t && (t->kind == TyKind::F32); }
bool is_f64(Ty t) { return t && (t->kind == TyKind::F64); }
bool is_bool(Ty t) { return t && (t->kind == TyKind::Bool); }
bool is_int(Ty t) { return is_i32(t) || is_u32(t) || is_i64(t) || is_u64(t); }
bool is_float(Ty t) { return is_f32(t) || is_f64(t); }

int64_t readInt(const Val& v, Ty t) {
    if (is_u32(t)) return static_cast<int64_t>(static_cast<uint32_t>(v.u));
    if (is_u64(t)) return static_cast<int64_t>(v.u);
    return v.i;
}
uint64_t readUInt(const Val& v, Ty t) {
    if (is_u32(t)) return static_cast<uint32_t>(v.u);
    if (is_u64(t)) return v.u;
    return static_cast<uint64_t>(v.i);
}
double readFloat(const Val& v, Ty t) {
    return is_f32(t) ? static_cast<double>(static_cast<float>(v.f)) : v.f;
}
void writeInt(Val& v, Ty t, int64_t x) {
    if (is_u32(t)) v.u = static_cast<uint32_t>(x);
    else if (is_u64(t)) v.u = static_cast<uint64_t>(x);
    else v.i = x;
}
void writeFloat(Val& v, Ty t, double d) {
    if (is_f32(t)) v.f = static_cast<double>(static_cast<float>(d));
    else v.f = d;
}

class Interp {
public:
    Interp(MirModule& module, const MirInterpOptions& opts) : mod_(module), opts_(opts) {}

    MirInterpResult run(FuncId entry) {
        try {
            const FuncDecl& fd = mod_.func(entry);
            Frame fr;
            initFrame(fr, fd, nullptr);
            execute(fr, fd.body);
        } catch (const RuntimeError& e) {
            MirInterpResult r;
            r.ok = false;
            r.error = e.msg;
            r.exit_code = 3;
            return r;
        } catch (const MirThrown& e) {
            // 未捕获：与 qotrt_throw 同文案同退出码 4
            qotmir_throw(&e.val);
        }
        return {};
    }

private:
    struct Frame {
        std::vector<Val> locals;
        std::vector<std::pair<uint32_t, uint32_t>> handlers;  // (catch block, landing slot)
    };

    [[noreturn]] void fail(const std::string& msg) { throw RuntimeError{msg}; }

    void initFrame(Frame& fr, const FuncDecl& fd, const std::vector<Val>* argv) {
        const uint32_t n = fd.body.locals.len();
        fr.locals.assign(n, Val{});
        fr.handlers.clear();
        if (argv) {
            for (size_t k = 0; k < argv->size() && 1 + k < n; ++k) {
                fr.locals[1 + k] = (*argv)[k];
            }
        }
    }

    Val placeValue(Frame& fr, const Body& body, Place p) {
        if (!p.valid() || p.has_projections() || p.local.index() >= fr.locals.size())
            fail("MIR 直译器：暂不支持带投影/越界的 Place");
        (void)body;
        return fr.locals[p.local.index()];
    }

    void storePlace(Frame& fr, const Body& body, Place p, const Val& v) {
        if (!p.valid() || p.has_projections() || p.local.index() >= fr.locals.size())
            fail("MIR 直译器：暂不支持带投影/越界的 Place");
        (void)body;
        fr.locals[p.local.index()] = v;
    }

    Ty placeType(const Body& body, Place p) {
        if (!p.valid() || p.local.index() >= body.locals.len()) return nullptr;
        return body.locals[p.local].ty;
    }

    const ConstValue& constant(const Body& body, ConstId id) {
        if (!id.valid() || id.index() >= body.consts.len()) fail("MIR 常量索引越界");
        return body.consts[id];
    }

    Val makeConst(Ty ty, const ConstValue& c) {
        Val v;
        if (is_any(ty)) {
            switch (c.kind) {
                case ConstKind::Int: qotmir_const_int(&v.any, c.i); break;
                case ConstKind::Float: qotmir_const_num(&v.any, c.f); break;
                case ConstKind::Bool: qotmir_const_bool(&v.any, c.b ? 1 : 0); break;
                case ConstKind::Str:
                    qotmir_const_str(&v.any, c.s.data(), static_cast<long long>(c.s.size()));
                    break;
                case ConstKind::None: qotmir_const_null(&v.any); break;
            }
            return v;
        }
        if (is_bool(ty)) {
            if (c.kind == ConstKind::Bool) v.b = c.b ? 1 : 0;
            else if (c.kind == ConstKind::Int) v.b = c.i != 0;
            else fail("标量 Bool 常量类型不匹配");
            return v;
        }
        if (is_int(ty)) {
            if (c.kind == ConstKind::Int) writeInt(v, ty, c.i);
            else if (c.kind == ConstKind::Bool) writeInt(v, ty, c.b ? 1 : 0);
            else fail("标量整数常量类型不匹配");
            return v;
        }
        if (is_float(ty)) {
            if (c.kind == ConstKind::Float) writeFloat(v, ty, c.f);
            else if (c.kind == ConstKind::Int) writeFloat(v, ty, static_cast<double>(c.i));
            else fail("标量浮点常量类型不匹配");
            return v;
        }
        fail(std::string("不支持的常量目标类型：") + kindName(ty));
    }

    Val convertCast(const Val& src, Ty srcTy, Ty dstTy, int32_t castKind) {
        Val out;
        switch (castKind) {
            case MC_I32_TO_I64:
                writeInt(out, dstTy, static_cast<int64_t>(static_cast<int32_t>(src.i)));
                return out;
            case MC_I32_TO_F64:
            case MC_I32_TO_F32:
                writeFloat(out, dstTy, static_cast<double>(static_cast<int32_t>(src.i)));
                return out;
            case MC_U32_TO_I64:
                writeInt(out, dstTy, static_cast<uint32_t>(src.u));
                return out;
            case MC_U32_TO_U64:
                writeInt(out, dstTy, static_cast<int64_t>(static_cast<uint32_t>(src.u)));
                return out;
            case MC_F32_TO_F64:
                writeFloat(out, dstTy, static_cast<float>(src.f));
                return out;
            case MC_I64_TO_F64:
                writeFloat(out, dstTy, static_cast<double>(src.i));
                return out;
            case MC_U32_TO_F64:
                writeFloat(out, dstTy, static_cast<double>(static_cast<uint32_t>(src.u)));
                return out;
            case MC_U64_TO_F64:
                writeFloat(out, dstTy, static_cast<double>(src.u));
                return out;
            case MC_F64_TO_I64:
                writeInt(out, dstTy, static_cast<int64_t>(src.f));
                return out;
            case MC_F64_TO_I32:
                writeInt(out, dstTy, static_cast<int32_t>(src.f));
                return out;
            case MC_I64_TO_I32:
                writeInt(out, dstTy, static_cast<int32_t>(src.i));
                return out;
            case MC_I32_TO_U32:
                writeInt(out, dstTy, static_cast<int64_t>(static_cast<uint32_t>(src.i)));
                return out;
            case MC_I64_TO_U64:
                writeInt(out, dstTy, src.i);
                return out;
            case MC_U64_TO_I64:
                writeInt(out, dstTy, static_cast<int64_t>(src.u));
                return out;
            case MC_F64_TO_F32:
                writeFloat(out, dstTy, static_cast<float>(src.f));
                return out;
            case MC_BOOL_TO_I64:
                writeInt(out, dstTy, src.b ? 1 : 0);
                return out;
            case MC_I64_TO_U32:
                writeInt(out, dstTy, static_cast<int64_t>(static_cast<uint32_t>(src.i)));
                return out;
            case MC_I64_TO_F32:
                writeFloat(out, dstTy, static_cast<float>(static_cast<double>(src.i)));
                return out;
            case MC_I64_TO_BOOL:
                if (is_bool(srcTy)) out.b = src.b != 0 ? 1 : 0;
                else if (is_float(srcTy)) out.b = readFloat(src, srcTy) != 0.0 ? 1 : 0;
                else out.b = readInt(src, srcTy) != 0 ? 1 : 0;
                return out;
            case MC_ANY_TO_I64: {
                if (!is_any(srcTy)) fail("MC_ANY_TO_I64 源类型不是 Any");
                writeInt(out, dstTy, qotmir_to_i64(&src.any));
                return out;
            }
            case MC_ANY_TO_I32: {
                if (!is_any(srcTy)) fail("MC_ANY_TO_I32 源类型不是 Any");
                writeInt(out, dstTy, static_cast<int32_t>(qotmir_to_i64(&src.any)));
                return out;
            }
            case MC_ANY_TO_U64: {
                if (!is_any(srcTy)) fail("MC_ANY_TO_U64 源类型不是 Any");
                writeInt(out, dstTy, qotmir_to_i64(&src.any));
                return out;
            }
            case MC_ANY_TO_F64: {
                if (!is_any(srcTy)) fail("MC_ANY_TO_F64 源类型不是 Any");
                writeFloat(out, dstTy, qotmir_to_f64(&src.any));
                return out;
            }
            case MC_ANY_TO_F32: {
                if (!is_any(srcTy)) fail("MC_ANY_TO_F32 源类型不是 Any");
                writeFloat(out, dstTy, static_cast<float>(qotmir_to_f64(&src.any)));
                return out;
            }
            case MC_ANY_TO_BOOL: {
                if (!is_any(srcTy)) fail("MC_ANY_TO_BOOL 源类型不是 Any");
                out.b = qotmir_truthy(&src.any) ? 1 : 0;
                return out;
            }
            case MC_I64_TO_ANY:
            case MC_I32_TO_ANY:
            case MC_U64_TO_ANY:
            case MC_U32_TO_ANY: {
                long long x = static_cast<long long>(readInt(src, srcTy));
                if (is_u32(srcTy)) x = static_cast<long long>(static_cast<uint32_t>(src.u));
                if (is_u64(srcTy)) x = static_cast<long long>(src.u);
                qotmir_const_int(&out.any, x);
                return out;
            }
            case MC_F64_TO_ANY:
            case MC_F32_TO_ANY:
                qotmir_const_num(&out.any, readFloat(src, srcTy));
                return out;
            case MC_BOOL_TO_ANY:
                qotmir_const_bool(&out.any, src.b);
                return out;
            case MC_ANY_TO_ANY:
                return src;
            default:
                fail("不支持的 Cast 种类: " + std::to_string(castKind));
        }
    }

    Val evalBin(const Body& body, const Rvalue& rv, Ty dstTy, Ty aTy, Ty bTy,
                const Val& av, const Val& bv) {
        (void)body;
        Val out;
        if (is_any(dstTy)) {
            QotMirV16 l = av.any;
            QotMirV16 r = bv.any;
            QotMirV16 o{};
            qotmir_arith(rv.bin_op, &l, &r, &o);
            out.any = o;
            return out;
        }
        const int32_t op = rv.bin_op;
        if (op >= MB_BITAND && op <= MB_SHR) {
            if (!is_int(dstTy) && !is_bool(dstTy)) fail("位运算只能用于标量整数");
            uint64_t x = readUInt(av, aTy), y = readUInt(bv, bTy);
            if (op == MB_BITAND) x &= y;
            else if (op == MB_BITOR) x |= y;
            else if (op == MB_BITXOR) x ^= y;
            else if (op == MB_SHL) x <<= (y & 63);
            else x >>= (y & 63);
            writeInt(out, dstTy, static_cast<int64_t>(x));
            return out;
        }
        if (op >= MB_GT && op <= MB_NE) {
            if (!is_bool(dstTy)) fail("比较结果必须是 bool");
            int cmp = 0;
            if (is_float(aTy) || is_float(bTy)) {
                const double a = is_float(aTy) ? readFloat(av, aTy) : static_cast<double>(readInt(av, aTy));
                const double b = is_float(bTy) ? readFloat(bv, bTy) : static_cast<double>(readInt(bv, bTy));
                const bool nan = std::isnan(a) || std::isnan(b);
                if (op == MB_EQ) out.b = (!nan && a == b) ? 1 : 0;
                else if (op == MB_NE) out.b = (nan || a != b) ? 1 : 0;
                else if (op == MB_GT) out.b = (!nan && a > b) ? 1 : 0;
                else if (op == MB_LT) out.b = (!nan && a < b) ? 1 : 0;
                else if (op == MB_GE) out.b = (!nan && a >= b) ? 1 : 0;
                else out.b = (!nan && a <= b) ? 1 : 0;
                return out;
            }
            const bool uns = is_u32(aTy) || is_u64(aTy) || is_u32(bTy) || is_u64(bTy);
            if (uns) {
                const uint64_t a = readUInt(av, aTy), b = readUInt(bv, bTy);
                cmp = (a < b) ? -1 : (a > b ? 1 : 0);
            } else {
                const int64_t a = readInt(av, aTy), b = readInt(bv, bTy);
                cmp = (a < b) ? -1 : (a > b ? 1 : 0);
            }
            if (op == MB_EQ) out.b = cmp == 0;
            else if (op == MB_NE) out.b = cmp != 0;
            else if (op == MB_GT) out.b = cmp > 0;
            else if (op == MB_LT) out.b = cmp < 0;
            else if (op == MB_GE) out.b = cmp >= 0;
            else out.b = cmp <= 0;
            return out;
        }
        if (op == MB_IDIV || op == MB_IMOD) {
            if (!is_int(dstTy) && !(is_bool(dstTy) && false)) fail("int_div/int_mod 结果必须是整数");
            const bool is64 = is_i64(dstTy) || is_u64(dstTy);
            const bool uns = is_u32(dstTy) || is_u64(dstTy);
            const uint64_t au = readUInt(av, aTy), bu = readUInt(bv, bTy);
            const int64_t ai = readInt(av, aTy), bi = readInt(bv, bTy);
            if (op == MB_IDIV) {
                if (uns) writeInt(out, dstTy, is64 ? (int64_t)qotmir_idiv_u64(au, bu)
                                                   : (int64_t)qotmir_idiv_u32((unsigned)au, (unsigned)bu));
                else writeInt(out, dstTy, is64 ? qotmir_idiv_i64(ai, bi)
                                               : (int64_t)qotmir_idiv_i32((int)ai, (int)bi));
            } else {
                if (uns) writeInt(out, dstTy, is64 ? (int64_t)qotmir_imod_u64(au, bu)
                                                   : (int64_t)qotmir_imod_u32((unsigned)au, (unsigned)bu));
                else writeInt(out, dstTy, is64 ? qotmir_imod_i64(ai, bi)
                                               : (int64_t)qotmir_imod_i32((int)ai, (int)bi));
            }
            return out;
        }
        if (op == MB_AND || op == MB_OR) {
            if (!is_bool(dstTy)) fail("逻辑运算结果必须是 bool");
            const int a = is_bool(aTy) ? av.b != 0 : (is_int(aTy) ? readInt(av, aTy) != 0 : av.f != 0.0);
            const int b = is_bool(bTy) ? bv.b != 0 : (is_int(bTy) ? readInt(bv, bTy) != 0 : bv.f != 0.0);
            out.b = (op == MB_AND) ? (a && b) : (a || b);
            return out;
        }
        if (is_float(dstTy)) {
            const double a = is_float(aTy) ? readFloat(av, aTy) : static_cast<double>(readInt(av, aTy));
            const double b = is_float(bTy) ? readFloat(bv, bTy) : static_cast<double>(readInt(bv, bTy));
            double r = 0.0;
            switch (op) {
                case MB_ADD: r = a + b; break;
                case MB_SUB: r = a - b; break;
                case MB_MUL: r = a * b; break;
                case MB_DIV: r = a / b; break;
                case MB_MOD: r = std::fmod(a, b); break;
                case MB_POW: r = std::pow(a, b); break;
                default: fail("浮点未知二元运算: " + std::to_string(op));
            }
            writeFloat(out, dstTy, r);
            return out;
        }
        if (is_int(dstTy)) {
            const uint64_t au = readUInt(av, aTy), bu = readUInt(bv, bTy);
            const int64_t ai = readInt(av, aTy), bi = readInt(bv, bTy);
            if (is_u32(dstTy) || is_u64(dstTy)) {
                const bool is64 = is_u64(dstTy);
                switch (op) {
                    case MB_ADD: writeInt(out, dstTy, is64 ? (int64_t)qotmir_add_u64(au, bu) : (int64_t)qotmir_add_u32((unsigned)au, (unsigned)bu)); break;
                    case MB_SUB: writeInt(out, dstTy, is64 ? (int64_t)qotmir_sub_u64(au, bu) : (int64_t)qotmir_sub_u32((unsigned)au, (unsigned)bu)); break;
                    case MB_MUL: writeInt(out, dstTy, is64 ? (int64_t)qotmir_mul_u64(au, bu) : (int64_t)qotmir_mul_u32((unsigned)au, (unsigned)bu)); break;
                    case MB_MOD: writeInt(out, dstTy, is64 ? (int64_t)qotmir_rem_u64(au, bu) : (int64_t)qotmir_rem_u32((unsigned)au, (unsigned)bu)); break;
                    case MB_DIV: fail("无符号整数 `/` 应已提升为 f64 除法");
                    default: fail("无符号整数未知二元运算: " + std::to_string(op));
                }
                return out;
            }
            switch (op) {
                case MB_ADD: writeInt(out, dstTy, is_i32(dstTy) ? (int64_t)qotmir_add_i32((int)ai, (int)bi) : qotmir_add_i64(ai, bi)); break;
                case MB_SUB: writeInt(out, dstTy, is_i32(dstTy) ? (int64_t)qotmir_sub_i32((int)ai, (int)bi) : qotmir_sub_i64(ai, bi)); break;
                case MB_MUL: writeInt(out, dstTy, is_i32(dstTy) ? (int64_t)qotmir_mul_i32((int)ai, (int)bi) : qotmir_mul_i64(ai, bi)); break;
                case MB_MOD: writeInt(out, dstTy, is_i32(dstTy) ? (int64_t)qotmir_rem_i32((int)ai, (int)bi) : qotmir_rem_i64(ai, bi)); break;
                case MB_DIV: fail("整数 `/` 应已提升为 f64 除法");
                default: fail("整数未知二元运算: " + std::to_string(op));
            }
            return out;
        }
        fail(std::string("不支持的 Bin 目标类型：") + kindName(dstTy));
    }

    Val evalUn(Ty dstTy, Ty srcTy, int32_t op, const Val& sv) {
        Val out;
        if (is_any(dstTy)) {
            QotMirV16 a = sv.any;
            QotMirV16 o{};
            qotmir_unary(op, &a, &o);
            out.any = o;
            return out;
        }
        if (op == MU_NOT) {
            if (!is_bool(dstTy)) fail("逻辑非结果必须是 bool");
            int t = 0;
            if (is_bool(srcTy)) t = sv.b != 0;
            else if (is_int(srcTy)) t = readInt(sv, srcTy) != 0;
            else if (is_float(srcTy)) t = readFloat(sv, srcTy) != 0.0;
            else fail("不支持的取非源类型");
            out.b = t ? 0 : 1;
            return out;
        }
        if (op == MU_NEG) {
            if (is_float(dstTy)) {
                const double v = is_float(srcTy) ? readFloat(sv, srcTy) : static_cast<double>(readInt(sv, srcTy));
                writeFloat(out, dstTy, -v);
                return out;
            }
            if (is_int(dstTy)) {
                if (is_u32(dstTy)) { out.u = static_cast<uint32_t>(-static_cast<int64_t>(static_cast<uint32_t>(sv.u))); return out; }
                if (is_u64(dstTy)) { out.u = static_cast<uint64_t>(-static_cast<int64_t>(sv.u)); return out; }
                if (is_i32(dstTy)) { writeInt(out, dstTy, qotmir_sub_i32(0, static_cast<int32_t>(sv.i))); return out; }
                writeInt(out, dstTy, qotmir_sub_i64(0, sv.i));
                return out;
            }
            fail("不支持的取负目标类型");
        }
        if (op == MU_BITNOT) {
            if (!is_int(dstTy)) fail("按位取反只支持整数");
            writeInt(out, dstTy, ~static_cast<int64_t>(readInt(sv, srcTy)));
            return out;
        }
        fail("未知一元运算: " + std::to_string(op));
    }

    void execStatement(Frame& fr, const Body& body, const Statement& s, uint32_t curBlock) {
        switch (s.op) {
            case Op::Nop:
                return;
            case Op::Retain:
            case Op::Release:
            case Op::Drop:
            case Op::Trace:
            case Op::ArenaPush:
            case Op::ArenaReset:
            case Op::SetDiscriminant:
                execOwnershipStmt(fr, body, s);
                return;
            case Op::TryEnter: {
                // 当前块的 SwitchInt 命中分支即 catch 入口
                uint32_t catchBlk = kInvalidId;
                const Terminator& t = body.blocks[BlockId(curBlock)].terminator;
                if (t.op == Op::SwitchInt && t.cases_n > 0 &&
                    t.cases_off < body.switch_cases.size())
                    catchBlk = body.switch_cases[t.cases_off].target.index();
                fr.handlers.emplace_back(catchBlk, s.disc);
                Val v;
                v.b = 0;  // 正常进入
                storePlace(fr, body, s.place, v);
                return;
            }
            case Op::TryLeave: {
                // 展开路径上宿主已弹出对应处理器，此处幂等忽略
                if (!fr.handlers.empty() && fr.handlers.back().second == s.disc)
                    fr.handlers.pop_back();
                return;
            }
            case Op::Assign:
                break;
            default:
                fail(std::string("MIR 直译器：未知语句 opcode ") + op_name(s.op));
        }

        // Assign
        if (!s.place.valid() || s.place.has_projections()) fail("赋值目标 Place 不支持投影或为空");
        const Ty dstTy = placeType(body, s.place);
        const Rvalue& rv = s.rvalue;
        Val result{};
        switch (rv.op) {
            case Op::Copy:
            case Op::Move: {
                if (!rv.a.valid()) fail("Copy/Move 缺少源 Place");
                const Ty srcTy = placeType(body, rv.a);
                const Val sv = placeValue(fr, body, rv.a);
                if (is_any(dstTy) != is_any(srcTy))
                    fail("Copy/Move 源与目标域不一致（应先显式 Cast）");
                if (is_any(dstTy)) result.any = sv.any;
                else result = sv;
                break;
            }
            case Op::Const: {
                result = makeConst(dstTy, constant(body, rv.constant));
                break;
            }
            case Op::Bin: {
                const Ty aTy = placeType(body, rv.a);
                const Ty bTy = placeType(body, rv.b);
                if (!rv.a.valid() || !rv.b.valid() || !aTy || !bTy) fail("Bin 操作数无效");
                const Val av = placeValue(fr, body, rv.a);
                const Val bv = placeValue(fr, body, rv.b);
                if (is_any(dstTy)) {
                    if (!is_any(aTy) || !is_any(bTy)) fail("动态域 Bin 的操作数必须同为 Any");
                } else if (is_any(aTy) || is_any(bTy)) {
                    fail("标量域 Bin 的操作数不能是 Any");
                }
                result = evalBin(body, rv, dstTy, aTy, bTy, av, bv);
                break;
            }
            case Op::Un: {
                const Ty aTy = placeType(body, rv.a);
                if (!rv.a.valid() || !aTy) fail("Un 操作数无效");
                const Val av = placeValue(fr, body, rv.a);
                if (is_any(dstTy) != is_any(aTy)) fail("Un 源与目标域不一致");
                result = evalUn(dstTy, aTy, rv.un_op, av);
                break;
            }
            case Op::Cast: {
                const Ty aTy = placeType(body, rv.a);
                if (!rv.a.valid() || !aTy) fail("Cast 源无效");
                const Val av = placeValue(fr, body, rv.a);
                result = convertCast(av, aTy, dstTy, rv.un_op);
                break;
            }
            case Op::Thrown: {
                result.any = thrown_;
                break;
            }
            default:
                fail(std::string("MIR 直译器：暂不支持 rvalue ") + op_name(rv.op));
        }
        storePlace(fr, body, s.place, result);
    }

    void execOwnershipStmt(Frame& fr, const Body& body, const Statement& s) {
        if (s.op == Op::ArenaPush) { qotmir_arena_push(); return; }
        if (s.op == Op::ArenaReset) { qotmir_arena_reset(); return; }
        if (s.op == Op::SetDiscriminant) fail("MIR 直译器：SetDiscriminant 暂不支持");
        const Ty ty = placeType(body, s.place);
        if (!ty) fail("所有权语句 Place 类型无效");
        Val& slot = fr.locals.at(s.place.local.index());
        void* ptr = is_any(ty) ? static_cast<void*>(&slot.any) : static_cast<void*>(&slot);
        switch (s.op) {
            case Op::Retain: qotmir_retain(ptr); break;
            case Op::Release: qotmir_release(ptr); break;
            case Op::Drop: qotmir_drop(ptr); break;
            case Op::Trace: qotmir_trace(ptr); break;
            default: break;
        }
    }

    Val execCall(Frame& fr, const Body& body, const Terminator& t) {
        if (!t.callee.valid() || t.callee.index() >= mod_.count()) fail("Call 缺少有效 callee");
        const FuncDecl& callee = mod_.func(t.callee);
        const uint32_t argc = t.operands.n;
        std::vector<Val> args;
        args.reserve(argc);
        std::vector<Ty> argTys;
        argTys.reserve(argc);
        for (uint32_t i = 0; i < argc; ++i) {
            const uint32_t idx = t.operands.off + i;
            if (idx >= body.operand_pool.size()) fail("Call 操作数池越界");
            const Place ap = body.operand_pool[idx];
            args.push_back(placeValue(fr, body, ap));
            argTys.push_back(placeType(body, ap));
        }

        if (callee.is_builtin) {
            std::vector<QotMirV16> raw(argc);
            for (uint32_t i = 0; i < argc; ++i) {
                if (!is_any(argTys[i])) fail("内建调用实参必须是 Any（应先装箱）");
                raw[i] = args[i].any;
            }
            QotMirV16 out{};
            if (callee.builtin_id == QMIR_BI_BY_NAME) {
                const std::string nm = callee.name.rfind("builtin:", 0) == 0
                                           ? callee.name.substr(8) : callee.name;
                qotmir_builtin_by_name(nm.c_str(), &out, argc ? raw.data() : nullptr,
                                       static_cast<int>(argc));
            } else {
                qotmir_builtin(callee.builtin_id, &out, argc ? raw.data() : nullptr,
                               static_cast<int>(argc));
            }
            Val r;
            r.any = out;
            return r;
        }
        if (callee.is_extern) fail("MIR 直译器：外部 C 函数调用暂不支持: " + callee.name);

        if (argc != callee.sig.params.size())
            fail("函数 " + callee.name + " 实参数量不匹配（Round 2 子集暂不支持缺省补 null）");
        if (depth_ + 1 > opts_.max_depth) fail("递归深度超限: " + callee.name);

        Frame child;
        initFrame(child, callee, nullptr);
        for (size_t i = 0; i < argc; ++i) {
            const Ty want = callee.sig.params[i];
            const Ty have = argTys[i];
            if (is_any(want) != is_any(have))
                fail("调用 " + callee.name + " 的第 " + std::to_string(i + 1) +
                     " 个实参域不匹配（缺少显式 Cast）");
            if (is_any(want)) child.locals[1 + i].any = args[i].any;
            else child.locals[1 + i] = args[i];
        }
        const Body& cbody = callee.body;
        depth_++;
        execute(child, cbody);
        depth_--;
        return child.locals[0];
    }

    void execTerminator(Frame& fr, const Body& body, const Terminator& t, uint32_t& nextBlock,
                        bool& returned) {
        switch (t.op) {
            case Op::Goto: {
                if (!t.target.valid() || t.target.index() >= body.blocks.len()) fail("Goto 目标越界");
                nextBlock = t.target.index();
                return;
            }
            case Op::SwitchInt: {
                const Ty ty = placeType(body, t.place);
                const Val cv = placeValue(fr, body, t.place);
                auto matchCase = [&](const SwitchCase& sc) -> bool {
                    const ConstValue& c = constant(body, sc.value);
                    if (is_any(ty)) return qotmir_truthy(&cv.any) != 0;
                    if (is_bool(ty)) {
                        const int b = (c.kind == ConstKind::Bool) ? (c.b ? 1 : 0) : (c.i != 0 ? 1 : 0);
                        return cv.b != 0 ? b == 1 : b == 0;
                    }
                    if (is_int(ty)) {
                        if (c.kind != ConstKind::Int) fail("SwitchInt case 常量不是整数");
                        if (is_u32(ty) || is_u64(ty)) return readUInt(cv, ty) == static_cast<uint64_t>(c.i);
                        return readInt(cv, ty) == c.i;
                    }
                    fail("SwitchInt 条件类型不支持");
                };
                for (uint32_t i = 0; i < t.cases_n; ++i) {
                    const uint32_t idx = t.cases_off + i;
                    if (idx >= body.switch_cases.size()) fail("SwitchInt case 越界");
                    if (matchCase(body.switch_cases[idx])) {
                        nextBlock = body.switch_cases[idx].target.index();
                        return;
                    }
                }
                if (!t.otherwise.valid() || t.otherwise.index() >= body.blocks.len())
                    fail("SwitchInt otherwise 越界");
                nextBlock = t.otherwise.index();
                return;
            }
            case Op::Return: {
                if (t.place.valid() && t.place.local.index() != 0) {
                    const Val v = placeValue(fr, body, t.place);
                    fr.locals[0] = v;
                }
                returned = true;
                return;
            }
            case Op::Call: {
                const Val r = execCall(fr, body, t);
                if (t.place.valid()) {
                    const Ty dstTy = placeType(body, t.place);
                    const Ty retTy = mod_.func(t.callee).sig.ret;
                    if (!dstTy) fail("Call 目标 Place 类型无效");
                    if (is_any(dstTy)) {
                        if (!is_any(retTy)) fail("Call 动态目标类型不匹配");
                        storePlace(fr, body, t.place, r);
                    } else {
                        if (is_any(retTy)) fail("Call 标量目标类型不匹配");
                        storePlace(fr, body, t.place, r);
                    }
                }
                if (!t.target.valid() || t.target.index() >= body.blocks.len())
                    fail("Call 正常后继越界");
                nextBlock = t.target.index();
                return;
            }
            case Op::DropTerm: {
                const Ty ty = placeType(body, t.place);
                if (ty) {
                    Val& slot = fr.locals.at(t.place.local.index());
                    qotmir_drop(is_any(ty) ? static_cast<void*>(&slot.any) : static_cast<void*>(&slot));
                }
                if (!t.target.valid() || t.target.index() >= body.blocks.len())
                    fail("DropTerm 正常后继越界");
                nextBlock = t.target.index();
                return;
            }
            case Op::Throw: {
                if (!t.place.valid()) throw MirThrown{thrown_};
                Val v = placeValue(fr, body, t.place);
                qotmir_retain(&v.any);  // 一份所有权移交异常通道
                throw MirThrown{v.any};
            }
            case Op::Unreachable:
                fail("执行到 Unreachable（非法路径）");
            default:
                fail(std::string("MIR 直译器：未知终结符 ") + op_name(t.op));
        }
    }

    void execute(Frame& fr, const Body& body) {
        uint32_t block = 0;
        for (;;) {
            try {
                for (;;) {
                    if (++steps_ > opts_.max_steps) fail("执行步数超限（疑似死循环）");
                    if (block >= body.blocks.len()) fail("块号越界");
                    const BlockData& blk = body.blocks[BlockId(block)];
                    for (const Statement& s : blk.statements) {
                        execStatement(fr, body, s, block);
                    }
                    uint32_t next = block;
                    bool returned = false;
                    execTerminator(fr, body, blk.terminator, next, returned);
                    if (returned) return;
                    block = next;
                }
            } catch (const MirThrown& e) {
                if (fr.handlers.empty()) throw;
                const uint32_t target = fr.handlers.back().first;
                fr.handlers.pop_back();
                thrown_ = e.val;
                block = target;
            }
        }
    }

    MirModule& mod_;
    MirInterpOptions opts_;
    uint64_t steps_ = 0;
    uint32_t depth_ = 0;
    QotMirV16 thrown_{};
};

}  // namespace

MirInterpResult mirInterpRun(MirModule& module, FuncId entry,
                             const MirInterpOptions& opts) {
    Interp interp(module, opts);
    return interp.run(entry);
}

}  // namespace qotc
