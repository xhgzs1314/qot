#include "qot/mir_interp.h"
#include "qot/mir_heap.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <vector>

extern "C" void qotrt_init_limits();

namespace qotc {
namespace {

// 第 10 轮：16 字节 union（与 QotMirV16 逐位同宽），替代原先 56B 的 5 字段结构体。
// 一个 local 的类型固定，Any 域用 any、标量域用 i/u/f/b，二者互斥，union 安全。
struct Val {
    union {
        QotMirV16 any;
        int64_t i;
        uint64_t u;
        double f;
        int b;
    };
    Val() : any{} {}
};
static_assert(sizeof(Val) == sizeof(QotMirV16), "Val must stay 16 bytes");

struct RuntimeError {
    std::string msg;
    int code = 2000;
};

// 直译器的异常载体：宿主 C++ 栈展开用于解释执行同一份 MIR 的
// TryEnter/TryLeave/Throw/Thrown 指令（与 QBE 侧的 qot_sjmp 互为同语义宿主实现）。
struct MirThrown {
    QotMirV16 val{};
};

// 与运行时逐位一致的数组/闭包布局（只读遍历与排序重排用）。
struct QArrView {
    int32_t len;
    int32_t cap;
    QotMirV16* a;
};
struct QClosureView {
    int32_t fn;
    int32_t pad;
    void* env;
};
struct QLenView {
    int32_t len;
};
inline uint8_t vtag(const QotMirV16& v) { return v.bytes[0]; }
inline void* vptr(const QotMirV16& v) {
    void* p = nullptr;
    std::memcpy(&p, v.bytes + 8, sizeof(p));
    return p;
}
inline void setTag(QotMirV16& v, uint8_t t) {
    std::memset(v.bytes, 0, sizeof(v.bytes));
    v.bytes[0] = t;
}
inline void setPtrVal(QotMirV16& v, uint8_t t, void* p) {
    std::memset(v.bytes, 0, sizeof(v.bytes));
    v.bytes[0] = t;
    std::memcpy(v.bytes + 8, &p, sizeof(p));
}
// 与 qotmir_truthy / qotrt_truthy_str 逐分支等价的内联真值判定（免外联 C 调用）。
inline int truthyV16(const QotMirV16& v) {
    switch (vtag(v)) {
        case QMIR_VT_NONE:
        case QMIR_VT_NULL:
            return 0;
        case QMIR_VT_BOOL:
        case QMIR_VT_NUM: {
            double d = 0;
            std::memcpy(&d, v.bytes + 8, 8);
            return d != 0.0 ? 1 : 0;
        }
        case QMIR_VT_INT: {
            long long i = 0;
            std::memcpy(&i, v.bytes + 8, 8);
            return i != 0 ? 1 : 0;
        }
        case QMIR_VT_STR:
        case QMIR_VT_ARR:
        case QMIR_VT_DICT:
            return static_cast<const QLenView*>(vptr(v))->len > 0 ? 1 : 0;
        default:
            return 1;
    }
}
// 标量 V16 直接构造（与 qotmir_const_int/num/bool/null 逐位一致）。
inline void setIntV16(QotMirV16& v, long long x) {
    setTag(v, QMIR_VT_INT);
    std::memcpy(v.bytes + 8, &x, 8);
}
inline void setNumV16(QotMirV16& v, double d) {
    setTag(v, QMIR_VT_NUM);
    std::memcpy(v.bytes + 8, &d, 8);
}
inline void setBoolV16(QotMirV16& v, bool b) {
    setTag(v, QMIR_VT_BOOL);
    const double d = b ? 1.0 : 0.0;
    std::memcpy(v.bytes + 8, &d, 8);
}
inline QotMirV16 ownedCopyV16(const QotMirV16& src) {
    QotMirV16 r = src;
    if (vtag(r) >= QMIR_VT_STR && vtag(r) <= QMIR_VT_OBJ) {
        if (qotmir_heap_is_managed(&r)) qotmir_retain(&r);
        else qotmir_heap_adopt(&r);
    }
    return r;
}
inline double numericOf(const QotMirV16& v, bool* ok) {
    *ok = true;
    if (vtag(v) == QMIR_VT_INT) {
        long long i = 0;
        std::memcpy(&i, v.bytes + 8, 8);
        return static_cast<double>(i);
    }
    if (vtag(v) == QMIR_VT_NUM || vtag(v) == QMIR_VT_BOOL) {
        double d = 0;
        std::memcpy(&d, v.bytes + 8, 8);
        return d;
    }
    *ok = false;
    return 0.0;
}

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
    if (is_bool(t)) return v.b ? 1 : 0;
    if (is_u32(t)) return static_cast<int64_t>(static_cast<uint32_t>(v.u));
    if (is_u64(t)) return static_cast<int64_t>(v.u);
    return v.i;
}
uint64_t readUInt(const Val& v, Ty t) {
    if (is_bool(t)) return v.b ? 1 : 0;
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

    MirInterpResult run(FuncId entry, const QotMirV16& genvV) {
        try {
            const FuncDecl& fd = mod_.func(entry);
            Frame& fr = frameAt(0);
            initFrame(fr, fd, nullptr);
            if (fr.locals.size() >= 3) {
                fr.locals[1].any = genvV;  // main 隐藏 genv 形参
                setTag(fr.locals[2].any, QMIR_VT_NULL);
            }
            execute(fr, fd.body);
        } catch (const RuntimeError& e) {
            MirInterpResult r;
            r.ok = false;
            r.error = e.msg;
            r.exit_code = 3;
            r.err_code = e.code;
            return r;
        } catch (const MirThrown& e) {
            // 未捕获：与 qotrt_throw 同文案同退出码 4
            qotmir_throw(&e.val);
        }
        return {};
    }

    void invokeHook(int32_t fnIndex, void* retV16, const void* argsV16, int32_t argc,
                    void* envRaw) {
        QotMirV16* out = static_cast<QotMirV16*>(retV16);
        if (out) setTag(*out, QMIR_VT_NULL);
        if (fnIndex < 0 || static_cast<uint32_t>(fnIndex) >= mod_.count()) return;
        const FuncDecl& fd = mod_.func(FuncId(static_cast<uint32_t>(fnIndex)));
        if (fd.is_builtin || fd.is_extern) return;
        const uint32_t nUser = fd.user_params;
        if (depth_ + 1 > opts_.max_depth) failDepth(depth_ + 1);
        const QotMirV16* src = static_cast<const QotMirV16*>(argsV16);
        auto rawArg = [&](int32_t i, QotMirV16* dst) {
            if (src && i >= 0 && i < argc) {
                *dst = ownedCopyV16(src[i]);
            } else {
                setTag(*dst, QMIR_VT_NONE);
            }
        };
        std::vector<QotMirV16> bound(nUser);
        const bool sugar = fd.param_required >= 0 || fd.param_rest_idx >= 0;
        if (sugar) {
            const int32_t nFixed = fd.param_rest_idx >= 0 ? fd.param_rest_idx
                                                          : static_cast<int32_t>(nUser);
            const int32_t required = fd.param_required >= 0 ? fd.param_required : 0;
            for (int32_t i = 0; i < nFixed && i < static_cast<int32_t>(nUser); ++i) {
                if (src && i < argc) {
                    bound[static_cast<size_t>(i)] = ownedCopyV16(src[i]);
                } else if (i >= required) {
                    setTag(bound[static_cast<size_t>(i)], QMIR_VT_NULL);
                } else {
                    setTag(bound[static_cast<size_t>(i)], QMIR_VT_NONE);
                }
            }
            if (fd.param_rest_idx >= 0 &&
                static_cast<size_t>(fd.param_rest_idx) < bound.size()) {
                QotMirV16 arr;
                qotmir_pack_rest(&arr, argsV16, fd.param_rest_idx, argc);
                bound[static_cast<size_t>(fd.param_rest_idx)] = arr;
            }
        } else {
            for (uint32_t i = 0; i < nUser; ++i) rawArg(static_cast<int32_t>(i), &bound[i]);
        }
        QotMirV16 genvV;
        qotmir_root_env_retain(&genvV);
        QotMirV16 cenvV;
        qotmir_env_from_raw_retain(&cenvV, envRaw);
        Frame& child = frameAt(depth_ + 1);
        initFrame(child, fd, nullptr);
        for (uint32_t i = 0; i < nUser; ++i) child.locals[1 + i].any = bound[i];
        if (child.locals.size() >= nUser + 3) {
            child.locals[1 + nUser].any = genvV;
            child.locals[2 + nUser].any = cenvV;
        }
        struct DepthGuard {
            uint32_t& d;
            ~DepthGuard() { --d; }
        } dg{depth_};
        depth_++;
        execute(child, fd.body);
        if (out) *out = child.locals[0].any;
    }

private:
    [[noreturn]] void failDepth(uint32_t depth) {
        throw RuntimeError{"递归深度超限（depth=" + std::to_string(depth) + "，上限 " +
                               std::to_string(opts_.max_depth) + "）",
                           2000};
    }

    struct Frame {
        std::vector<Val> locals;
        std::vector<std::pair<uint32_t, uint32_t>> handlers;  // (catch block, landing slot)
    };
    // 第 10 轮：按调用深度复用 Frame 缓冲，免每次 Call 分配 locals/handlers vector。
    std::deque<Frame> framePool_;
    Frame& frameAt(uint32_t depth) {
        if (framePool_.size() <= depth) framePool_.resize(depth + 1);
        return framePool_[depth];
    }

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

    const Val& placeValue(Frame& fr, const Body& body, Place p) {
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
                case ConstKind::Int: setIntV16(v.any, c.i); break;
                case ConstKind::Float: setNumV16(v.any, c.f); break;
                case ConstKind::Bool: setBoolV16(v.any, c.b); break;
                case ConstKind::Str:
                    qotmir_const_str(&v.any, c.s.data(), static_cast<long long>(c.s.size()));
                    break;
                case ConstKind::None: setTag(v.any, QMIR_VT_NULL); break;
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
                out.b = truthyV16(src.any) ? 1 : 0;
                return out;
            }
            case MC_I64_TO_ANY:
            case MC_I32_TO_ANY:
            case MC_U64_TO_ANY:
            case MC_U32_TO_ANY: {
                long long x = static_cast<long long>(readInt(src, srcTy));
                if (is_u32(srcTy)) x = static_cast<long long>(static_cast<uint32_t>(src.u));
                if (is_u64(srcTy)) x = static_cast<long long>(src.u);
                setIntV16(out.any, x);
                return out;
            }
            case MC_F64_TO_ANY:
            case MC_F32_TO_ANY:
                setNumV16(out.any, readFloat(src, srcTy));
                return out;
            case MC_BOOL_TO_ANY:
                setBoolV16(out.any, src.b != 0);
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
            case Op::Guard: {
                const Ty aTy = placeType(body, rv.a);
                if (!rv.a.valid() || !is_any(aTy)) fail("Guard 源必须是 Any 槽");
                const Val av = placeValue(fr, body, rv.a);
                result.b = qotmir_guard_tag(&av.any, rv.un_op) ? 1 : 0;
                break;
            }
            case Op::Thrown: {
                result.any = thrown_;
                qotmir_retain(&result.any);  // 产出新的 Owned 引用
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

    void runUnwindCleanup(Frame& fr, const Body& body, BlockId cu) {
        if (!cu.valid() || cu.index() >= body.blocks.len()) return;
        const BlockData& blk = body.blocks[cu];
        for (const Statement& s : blk.statements) execStatement(fr, body, s, cu.index());
    }

    Val execCall(Frame& fr, const Body& body, const Terminator& t) {
        try {
            return execCallInner(fr, body, t);
        } catch (const MirThrown&) {
            // 宿主 C++ 展开前执行本 Call 的 unwind cleanup 块（释放调用方死临时量），
            // 再转发给外层 execute 的 try 分发；与 QBE 的 MIR 资源守恒契约一致。
            runUnwindCleanup(fr, body, t.unwind);
            throw;
        }
    }

    Val execCallInner(Frame& fr, const Body& body, const Terminator& t) {
        if (!t.callee.valid() || t.callee.index() >= mod_.count()) fail("Call 缺少有效 callee");
        const FuncDecl& callee = mod_.func(t.callee);
        const uint32_t argc = t.operands.n;
        // 第 10 轮：小参数走栈上定长缓冲，免每次 Call 两/三次堆分配。
        Val argsSmall[8];
        Ty argTysSmall[8];
        std::vector<Val> argsBig;
        std::vector<Ty> argTysBig;
        if (argc > 8) { argsBig.resize(argc); argTysBig.resize(argc); }
        Val* args = argc > 8 ? argsBig.data() : argsSmall;
        Ty* argTys = argc > 8 ? argTysBig.data() : argTysSmall;
        for (uint32_t i = 0; i < argc; ++i) {
            const uint32_t idx = t.operands.off + i;
            if (idx >= body.operand_pool.size()) fail("Call 操作数池越界");
            const Place ap = body.operand_pool[idx];
            args[i] = placeValue(fr, body, ap);
            argTys[i] = placeType(body, ap);
        }

        if (callee.is_builtin) {
            QotMirV16 rawSmall[8];
            std::vector<QotMirV16> rawBig;
            if (argc > 8) rawBig.resize(argc);
            QotMirV16* raw = argc > 8 ? rawBig.data() : rawSmall;
            for (uint32_t i = 0; i < argc; ++i) {
                if (!is_any(argTys[i])) fail("内建调用实参必须是 Any（应先装箱）");
                raw[i] = args[i].any;
            }
            QotMirV16 out{};
            if (callee.builtin_id == QMIR_BI_BY_NAME) {
                const std::string nm = callee.name.rfind("builtin:", 0) == 0
                                           ? callee.name.substr(8) : callee.name;
                if (nm == "args_get") {
                    // mirrun 无用户实参（与旧 `qotc run` 口径一致）；避免宿主命令行混入
                    qotmir_heap_arr(&out, 0);
                } else if (callee.builtin_name_id >= 0) {
                    qotmir_builtin_by_id(callee.builtin_name_id, &out,
                                         argc ? raw : nullptr, static_cast<int>(argc));
                } else {
                    qotmir_builtin_by_name(nm.c_str(), &out, argc ? raw : nullptr,
                                           static_cast<int>(argc));
                }
            } else {
                qotmir_builtin(callee.builtin_id, &out, argc ? raw : nullptr,
                               static_cast<int>(argc));
            }
            Val r;
            r.any = out;
            return r;
        }
        if (callee.is_extern) fail("MIR 直译器：外部 C 函数调用暂不支持: " + callee.name);

        if (argc != callee.sig.params.size())
            fail("函数 " + callee.name + " 实参数量不匹配（Round 2 子集暂不支持缺省补 null）");
        if (depth_ + 1 > opts_.max_depth) failDepth(depth_ + 1);

        Frame& child = frameAt(depth_ + 1);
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
        struct DepthGuard {
            uint32_t& d;
            ~DepthGuard() { --d; }
        } dg{depth_};
        depth_++;
        execute(child, cbody);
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
                    if (is_any(ty)) return truthyV16(cv.any) != 0;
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
                // Throw 位置的 Owned 引用直接移交异常通道（与 QBE 侧 qotmir_throw 同律）
                throw MirThrown{v.any};
            }
            case Op::Unreachable:
                fail("执行到 Unreachable（非法路径）");
            default:
                fail(std::string("MIR 直译器：未知终结符 ") + op_name(t.op));
        }
    }

    // 第 10 轮：每 Body 缓存局部量是否 Any 域，供主循环热语句内联（Body 在
    // MirModule::funcs_ deque 中地址稳定）。
    struct BodyMeta {
        std::vector<uint8_t> isAny;
    };
    std::unordered_map<const Body*, BodyMeta> metaCache_;
    const BodyMeta& metaOf(const Body& body) {
        auto it = metaCache_.find(&body);
        if (it != metaCache_.end()) return it->second;
        BodyMeta m;
        const uint32_t n = body.locals.len();
        m.isAny.resize(n, 0);
        for (uint32_t i = 0; i < n; ++i)
            m.isAny[i] = is_any(body.locals[LocalId(i)].ty) ? 1 : 0;
        return metaCache_.emplace(&body, std::move(m)).first->second;
    }

    void execute(Frame& fr, const Body& body) {
        const BodyMeta& meta = metaOf(body);
        uint32_t block = 0;
        for (;;) {
            try {
                for (;;) {
                    if (++steps_ > opts_.max_steps) fail("执行步数超限（疑似死循环）");
                    if (block >= body.blocks.len()) fail("块号越界");
                    const BlockData& blk = body.blocks[BlockId(block)];
                    for (const Statement& s : blk.statements) {
                        // 热语句内联：Copy/Move（同域 16B 拷贝）、Any 标量常量、
                        // 动态 Retain/Release/Drop/Trace；其余走 execStatement。
                        if (s.op == Op::Assign) {
                            const Rvalue& rv = s.rvalue;
                            if ((rv.op == Op::Copy || rv.op == Op::Move) &&
                                s.place.valid() && !s.place.has_projections() &&
                                rv.a.valid() && !rv.a.has_projections() &&
                                s.place.local.index() < fr.locals.size() &&
                                rv.a.local.index() < fr.locals.size()) {
                                const uint32_t d = s.place.local.index();
                                const uint32_t a = rv.a.local.index();
                                if (d < meta.isAny.size() && a < meta.isAny.size() &&
                                    meta.isAny[d] == meta.isAny[a]) {
                                    fr.locals[d] = fr.locals[a];
                                    continue;
                                }
                            } else if (rv.op == Op::Const && s.place.valid() &&
                                       !s.place.has_projections() &&
                                       s.place.local.index() < fr.locals.size() &&
                                       rv.constant.valid() &&
                                       rv.constant.index() < body.consts.len()) {
                                const uint32_t d = s.place.local.index();
                                if (d < meta.isAny.size() && meta.isAny[d]) {
                                    const ConstValue& c = body.consts[rv.constant];
                                    QotMirV16& out = fr.locals[d].any;
                                    if (c.kind == ConstKind::Int) { setIntV16(out, c.i); continue; }
                                    if (c.kind == ConstKind::Float) { setNumV16(out, c.f); continue; }
                                    if (c.kind == ConstKind::Bool) { setBoolV16(out, c.b); continue; }
                                    if (c.kind == ConstKind::None) { setTag(out, QMIR_VT_NULL); continue; }
                                }
                            }
                        } else if ((s.op == Op::Retain || s.op == Op::Release ||
                                    s.op == Op::Drop || s.op == Op::Trace) &&
                                   s.place.valid() && !s.place.has_projections() &&
                                   s.place.local.index() < fr.locals.size() &&
                                   s.place.local.index() < meta.isAny.size() &&
                                   meta.isAny[s.place.local.index()]) {
                            void* p = &fr.locals[s.place.local.index()].any;
                            if (s.op == Op::Retain) qotmir_retain(p);
                            else if (s.op == Op::Release) qotmir_release(p);
                            else if (s.op == Op::Drop) qotmir_drop(p);
                            else qotmir_trace(p);
                            continue;
                        }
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

void hookBridge(void* ctx, int32_t fnIndex, void* retV16, const void* argsV16, int32_t argc,
                void* envRaw) {
    static_cast<Interp*>(ctx)->invokeHook(fnIndex, retV16, argsV16, argc, envRaw);
}

}  // namespace

MirInterpResult mirInterpRun(MirModule& module, FuncId entry,
                             const MirInterpOptions& opts) {
    Interp interp(module, opts);
    qotrt_init_limits();
    qotmir_set_invoke_hook(&hookBridge, &interp);
    qotmir_root_env_clear();
    QotMirV16 genvV{};
    qotmir_root_env_create(&genvV, static_cast<int32_t>(module.global_count));
    MirInterpResult res = interp.run(entry, genvV);
    qotmir_set_invoke_hook(nullptr, nullptr);
    qotmir_root_env_clear();
    return res;
}

}  // namespace qotc
