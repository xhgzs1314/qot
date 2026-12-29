// QOT-MIR 薄运行时桥实现：转调既有 qotrt_*（同一份语义），只暴露 C ABI。
//
// 与既有运行时的接口面刻意收窄到「指针传入 16 字节 V16」：
//   * qotrt_arith / qotrt_unary / qotrt_index_get / index_set / qotrt_output ...
//   这些 qotrt 函数的 V16 形参在 C++ ABI 下可能是不可见引用或隐藏返回指针；
//   本桥用与运行时逐位一致的本地 V16 定义（含非平凡拷贝构造）声明并调用，
//   保证 ABI 分类一致；对外全部是标量/指针的 extern "C"。
//
// 编译：g++ -std=c++17 -O2 -c qotc/runtime/qotmir_rt.cpp（见 build_qotmir_rt.py），
// 同时用于 qotc.exe（直译器）与 QBE 生成的 exe。

#include "qot/mir_rt.h"
#include "qot/mir_heap.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

// ---------------------------------------------------------------- V16（与 qot_aot_runtime.h 同布局/同非平凡拷贝控制）
enum QotType : uint8_t {
    VT_NONE = 0,
    VT_NULL = 1,
    VT_BOOL = 2,
    VT_NUM = 3,
    VT_STR = 4,
    VT_ARR = 5,
    VT_DICT = 6,
    VT_CLOSURE = 7,
    VT_ERR = 8,
    VT_ENV = 9,
    VT_OBJ = 10,
    VT_INT = 11
};

#define QRT_V16_U_BYTES(v) \
    (reinterpret_cast<char*>(const_cast<void*>( \
        static_cast<const volatile void*>(&(v).u))))

struct V16 {
    uint8_t t;
    uint8_t pad[7];
    union {
        double d;
        long long i;
        void* p;
    } u;

    V16() = default;
    V16(const V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
    }
    V16(const volatile V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
    }
    V16& operator=(const V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
        return *this;
    }
    V16& operator=(const volatile V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
        return *this;
    }
};
#undef QRT_V16_U_BYTES

static_assert(sizeof(V16) == 16, "V16 must be 16 bytes");
static_assert(offsetof(V16, u) == 8, "V16 payload at offset 8");

// ---- 与 qot_aot_runtime.h 逐位一致的运行时对象布局（仅转发读取/写入）----
struct QotMirObj { int32_t tid; V16 a[1]; };
struct QotMirArr { int32_t len; int32_t cap; V16* a; };
struct QotMirDict { int32_t size; int32_t cap; int32_t mask; int32_t grow_at; void* slots; };
struct QotMirEnv { int32_t n; QotMirEnv* parent; V16 a[1]; };
struct QotMirClosure { int32_t fn; void* env; };
struct QotMirStr {
    int32_t len;
    int32_t cap;
    char* s;
    uint64_t hash;
    uint8_t shared;
};
struct QotMirTypeDesc {
    const char* name;
    int32_t nfields;
    const int32_t* foff;
    const void* mfns;
};
// qotrt.lib / 解释器（interp.cpp）/ QBE 生成程序提供的进程级全局量。
extern QotMirTypeDesc qotrt_types[];
extern int qotrt_ntypes;
extern void (*qot_clo_fns[])(void*, void*, int, int, void*);
extern int qotrt_clo_count;

// ---------------------------------------------------------------- 被桥接的既有 qotrt_* 符号（qotrt.lib 导出 C 链接名）
struct QBuf {
    char* p;
    size_t len;
    size_t cap;
};

extern "C" {
extern int qotrt_cb_depth;
extern int qotrt_max_depth;
void qotrt_fail_depth(int depth);
int qotmir_mir_depth = 0;
struct QStr;  // 不透明；只需指针
void qotrt_arith(int op, V16* l, V16* r, V16* out);
void qotrt_unary(int op, V16* a, V16* out);
void qotrt_index_get(V16* c, V16* idx, V16* out);
void qotrt_index_set(V16* c, V16* idx, V16* val);
const char* qotrt_truthy_str(V16* v);
void qotrt_output(V16* args, int argc);
QStr* qotrt_str_new(const char* s, int32_t len);
V16 qotrt_glen(V16* args, int argc);
V16 qotrt_type(V16* args, int argc);
V16 qotrt_is_number(V16* args, int argc);
V16 qotrt_num_to_str(V16* args, int argc);
V16 qotrt_num_to_str_int(V16* args, int argc);
V16 qotrt_str_to_num(V16* args, int argc);
V16 qotrt_int_to_str(V16* args, int argc);
V16 qotrt_int_div(V16* args, int argc);
V16 qotrt_int_mod(V16* args, int argc);
void qotrt_fail_native_overflow(const char* op);
void qotrt_fail_native_divzero(const char* op);
void* qotrt_xalloc(size_t n);
void qotrt_xfree(void* p, size_t n);
void qotrt_index_get(V16* c, V16* idx, V16* out);
void qotrt_index_set(V16* c, V16* idx, V16* val);
V16 qotrt_push(V16* args, int argc);
void qotrt_tostring(V16* v, QBuf* b);
V16 qotrt_bit_and(V16* args, int argc);
V16 qotrt_bit_or(V16* args, int argc);
V16 qotrt_bit_xor(V16* args, int argc);
V16 qotrt_bit_not(V16* args, int argc);
V16 qotrt_bit_shl(V16* args, int argc);
V16 qotrt_bit_shr(V16* args, int argc);
V16 qotrt_iter_len(V16* args, int argc);
V16 qotrt_for_keys(V16* args, int argc);
}

namespace {

inline V16* asv(void* p) { return reinterpret_cast<V16*>(p); }
inline const V16* asv(const void* p) { return reinterpret_cast<const V16*>(p); }

inline void set_none(V16* v) {
    v->t = VT_NONE;
    v->u.p = nullptr;
}
inline void set_null(V16* v) {
    v->t = VT_NULL;
    v->u.p = nullptr;
}
inline void set_int(V16* v, long long x) {
    v->t = VT_INT;
    v->u.i = x;
}
inline void set_num(V16* v, double d) {
    v->t = VT_NUM;
    v->u.d = d;
}
inline void set_bool(V16* v, bool b) {
    v->t = VT_BOOL;
    v->u.d = b ? 1.0 : 0.0;
}

// ---- Round 5 运行期元数据（由 qotmir_register_class 注入）----
struct ClassMeta {
    std::string name;
    int32_t nfields = 0;
    std::vector<int32_t> foff;
    std::vector<int32_t> mfns;
};
std::deque<ClassMeta> g_classes;
V16 g_root_env;  // VT_ENV（持有一份 rc）
bool g_have_root_env = false;
QotMirInvokeHook g_hook = nullptr;
void* g_hook_ctx = nullptr;

inline bool is_heap_tag(uint8_t t) { return t >= VT_STR && t <= VT_OBJ; }

// 返回一份自有引用（managed → Retain；未托管堆对象 → 采纳拷贝；标量 → 值拷贝）。
V16 owned_copy(const V16& src) {
    V16 r = src;
    if (!is_heap_tag(r.t)) return r;
    if (qotmir_heap_is_managed(&r)) {
        qotmir_retain(&r);
    } else {
        qotmir_heap_adopt(&r);
    }
    return r;
}

inline void release_value(V16* v) {
    if (!v) return;
    if (is_heap_tag(v->t) && qotmir_heap_is_managed(v)) qotmir_release(v);
    v->t = VT_NONE;
    v->u.p = nullptr;
}
// 标量 tag 的 Retain/Release 是运行期 no-op：调用点先按 tag 过滤，免外联调用。
inline void release_arg(V16& v) {
    if (is_heap_tag(v.t)) qotmir_release(&v);
}

// ---- longjmp 展开清理栈（QBE AOT 异常着陆时回收运行期托管临时量/实参转移引用）----
std::vector<V16> g_unwind_refs;
inline void unwind_push_ref(const V16& v) { g_unwind_refs.push_back(v); }
inline void unwind_restore_to(size_t mark) {
    while (g_unwind_refs.size() > mark) {
        V16 v = g_unwind_refs.back();
        g_unwind_refs.pop_back();
        release_value(&v);
    }
}
size_t unwind_mark() { return g_unwind_refs.size(); }
struct UnwindScope {
    size_t mark;
    explicit UnwindScope(size_t m) : mark(m) {}
    ~UnwindScope() { if (g_unwind_refs.size() > mark) g_unwind_refs.resize(mark); }
};

int64_t as_int(const V16& v) {
    if (v.t == VT_INT) return v.u.i;
    if (v.t == VT_NUM) return static_cast<int64_t>(v.u.d);
    if (v.t == VT_BOOL) return v.u.d != 0.0 ? 1 : 0;
    return 0;
}

const char* as_str_data(const V16& v, int32_t* lenOut) {
    if (v.t != VT_STR || !v.u.p) {
        if (lenOut) *lenOut = 0;
        return "";
    }
    const QotMirStr* q = static_cast<const QotMirStr*>(v.u.p);
    if (lenOut) *lenOut = q->len;
    return q->s ? q->s : "";
}

int32_t class_fn_index(int32_t tid, int32_t mid) {
    if (tid < 0 || static_cast<size_t>(tid) >= g_classes.size()) return -1;
    const ClassMeta& c = g_classes[static_cast<size_t>(tid)];
    if (mid < 0 || static_cast<size_t>(mid) >= c.mfns.size()) return -1;
    return c.mfns[static_cast<size_t>(mid)];
}

void invoke_fn_index(int32_t fnIndex, V16* outRet, V16* borrowedArgs, int32_t argc,
                     void* envRaw) {
    if (outRet) set_null(outRet);
    if (fnIndex < 0) return;
    if (g_hook) {
        g_hook(g_hook_ctx, fnIndex, outRet, borrowedArgs, argc, envRaw);
        return;
    }
    if (fnIndex >= qotrt_clo_count) return;
    auto f = qot_clo_fns[fnIndex];
    if (!f) return;
    f(outRet, borrowedArgs, argc, 1, envRaw);
}

// 协议方法分发：tId 的 mid 存在则调用（borrowedArgs 借用，由被调包装/钩子
// 负责为 callee 形参 retain），返回 true 且 *out 为自有引用。
bool invoke_proto(int32_t tid, int32_t mid, V16* borrowedArgs, int32_t argc, V16* out) {
    const int32_t fn = class_fn_index(tid, mid);
    if (fn < 0) return false;
    invoke_fn_index(fn, out, borrowedArgs, argc, nullptr);
    return true;
}

// 对象没有 __to_str 时的确定性字符串化（"<ClassName>"）。
V16 object_default_str(int32_t tid) {
    V16 r;
    std::string s = "<";
    if (tid >= 0 && static_cast<size_t>(tid) < g_classes.size())
        s += g_classes[static_cast<size_t>(tid)].name;
    s += ">";
    qotmir_heap_str(&r, s.data(), static_cast<long long>(s.size()));
    return r;
}

bool obj_to_str(V16 obj, V16* out) {
    if (obj.t != VT_OBJ || !obj.u.p) return false;
    const int32_t tid = static_cast<QotMirObj*>(obj.u.p)->tid;
    V16 args[1] = {obj};
    return invoke_proto(tid, QMIR_PMID_TO_STR, args, 1, out);
}

// 把 qotrt_* 内部构造的未托管堆对象采纳进托管堆（owned 引用）。
V16 adoptResult(V16 r) {
    qotmir_heap_adopt(&r);
    return r;
}

V16 call_builtin_ret(int bi, V16* args, int argc, bool* transfer) {
    switch (bi) {
        case QMIR_BI_NUM_TO_STR_INT:
            return adoptResult(qotrt_num_to_str_int(args, argc));
        case QMIR_BI_NUM_TO_STR:
            return adoptResult(qotrt_num_to_str(args, argc));
        case QMIR_BI_GLEN:
            return qotrt_glen(args, argc);
        case QMIR_BI_STR_TO_NUM:
            return qotrt_str_to_num(args, argc);
        case QMIR_BI_INT_TO_STR:
            return adoptResult(qotrt_int_to_str(args, argc));
        case QMIR_BI_IS_NUMBER:
            return qotrt_is_number(args, argc);
        case QMIR_BI_TYPE:
            return adoptResult(qotrt_type(args, argc));
        case QMIR_BI_INT_DIV:
            return qotrt_int_div(args, argc);
        case QMIR_BI_INT_MOD:
            return qotrt_int_mod(args, argc);
        case QMIR_BI_STR: {
            if (argc < 1) { V16 r; set_none(&r); return r; }
            QBuf b = {nullptr, 0, 0};
            qotrt_tostring(&args[0], &b);
            V16 r;
            qotmir_heap_str(&r, b.p ? b.p : "", static_cast<long long>(b.len));
            if (b.p) qotrt_xfree(b.p, b.cap);
            return r;
        }
        case QMIR_BI_LEN:
            return qotrt_glen(args, argc);
        case QMIR_BI_PUSH: {
            if (argc < 2 || args[0].t != VT_ARR) {
                V16 b;
                set_bool(&b, false);
                return b;
            }
            for (int i = 1; i < argc; ++i) {
                qotmir_retain(&args[i]);
                transfer[i] = true;
            }
            return qotrt_push(args, argc);
        }
        case QMIR_BI_ARR_NEW: {
            V16 r;
            qotmir_heap_arr(&r, argc);
            for (int i = 0; i < argc; ++i) {
                qotmir_heap_arr_set(&r, i, &args[i]);  // 实参自有引用转入数组
                transfer[i] = true;
            }
            return r;
        }
        case QMIR_BI_DICT_NEW: {
            V16 r;
            qotmir_heap_dict(&r);
            for (int i = 0; i + 1 < argc; i += 2) {
                qotmir_heap_dict_set(&r, &args[i], &args[i + 1]);
                transfer[i] = transfer[i + 1] = true;
            }
            return r;
        }
        case QMIR_BI_INDEX_GET: {
            if (argc >= 2 && args[0].t == VT_OBJ && args[0].u.p) {
                const int32_t tid = static_cast<QotMirObj*>(args[0].u.p)->tid;
                V16 callArgs[2] = {args[0], args[1]};
                V16 r;
                if (invoke_proto(tid, QMIR_PMID_INDEX_GET, callArgs, 2, &r)) return r;
                V16 nv;
                set_null(&nv);
                return nv;
            }
            V16 r;
            if (argc >= 2) qotrt_index_get(&args[0], &args[1], &r);
            else set_none(&r);
            if (qotmir_heap_is_managed(&r)) qotmir_retain(&r);  // 返回自有引用
            else qotmir_heap_adopt(&r);
            return r;
        }
        case QMIR_BI_INDEX_SET: {
            if (argc >= 3) {
                if (args[0].t == VT_OBJ && args[0].u.p) {
                    const int32_t tid = static_cast<QotMirObj*>(args[0].u.p)->tid;
                    V16 callArgs[3] = {args[0], args[1], args[2]};
                    V16 r;
                    if (invoke_proto(tid, QMIR_PMID_INDEX_SET, callArgs, 3, &r))
                        release_value(&r);
                    V16 nv;
                    set_none(&nv);
                    return nv;
                }
                if (args[0].t == VT_DICT) {
                    qotmir_heap_dict_set(&args[0], &args[1], &args[2]);
                    // 键所有权转入 g_dict_keys，值所有权转入槽（与 DICT_NEW 同律）
                    transfer[1] = transfer[2] = true;
                    return V16();
                }
                qotmir_retain(&args[2]);
                qotrt_index_set(&args[0], &args[1], &args[2]);
                transfer[2] = true;  // 值所有权转入容器
            }
            V16 nv;
            set_none(&nv);
            return nv;
        }
        case QMIR_BI_BIT_AND: return qotrt_bit_and(args, argc);
        case QMIR_BI_BIT_OR:  return qotrt_bit_or(args, argc);
        case QMIR_BI_BIT_XOR: return qotrt_bit_xor(args, argc);
        case QMIR_BI_BIT_NOT: return qotrt_bit_not(args, argc);
        case QMIR_BI_BIT_SHL: return qotrt_bit_shl(args, argc);
        case QMIR_BI_BIT_SHR: return qotrt_bit_shr(args, argc);
        case QMIR_BI_ITER_LEN: {
            if (argc >= 1 && args[0].t == VT_OBJ && args[0].u.p) {
                const int32_t tid = static_cast<QotMirObj*>(args[0].u.p)->tid;
                V16 callArgs[1] = {args[0]};
                V16 r;
                if (invoke_proto(tid, QMIR_PMID_ITER_LEN, callArgs, 1, &r)) return r;
            }
            return qotrt_iter_len(args, argc);
        }
        case QMIR_BI_FOR_KEYS: {
            if (argc >= 1 && args[0].t == VT_OBJ && args[0].u.p) {
                const int32_t tid = static_cast<QotMirObj*>(args[0].u.p)->tid;
                V16 callArgs[1] = {args[0]};
                V16 r;
                if (invoke_proto(tid, QMIR_PMID_FOR_KEYS, callArgs, 1, &r)) return r;
                return owned_copy(args[0]);  // 序列协议：对象自身透传，后续按 __iter_len/__index_get 取元素
            }
            V16 r = qotrt_for_keys(args, argc);  // 非 dict 原样透传实参
            if (qotmir_heap_is_managed(&r)) qotmir_retain(&r);
            else adoptResult(r);
            return r;
        }
        // ---- Round 5 显式 Env / 闭包 / 对象 ----
        case QMIR_BI_ENV_NEW: {
            const int32_t n = argc >= 2 ? static_cast<int32_t>(as_int(args[1])) : 0;
            void* parent = (argc >= 1 && args[0].t == VT_ENV) ? args[0].u.p : nullptr;
            V16 out;
            qotmir_heap_env(&out, n < 0 ? 0 : n, parent);
            if (out.u.p) {
                QotMirEnv* e = static_cast<QotMirEnv*>(out.u.p);
                for (int32_t i = 0; i < n; ++i) {
                    e->a[i].t = VT_NULL;
                    e->a[i].u.p = nullptr;
                }
            }
            return out;
        }
        case QMIR_BI_ENV_GET:
        case QMIR_BI_ENV_UP_GET: {
            const bool up = (bi == QMIR_BI_ENV_UP_GET);
            const int32_t envArg = 0;
            const int32_t depth = up ? (argc >= 2 ? static_cast<int32_t>(as_int(args[1])) : 0) : 0;
            const int32_t idxArg = up ? 2 : 1;
            V16 nullv;
            set_null(&nullv);
            if (argc <= idxArg || args[envArg].t != VT_ENV || !args[envArg].u.p)
                return nullv;
            QotMirEnv* e = static_cast<QotMirEnv*>(args[envArg].u.p);
            for (int32_t d = 0; d < depth && e; ++d) e = e->parent;
            if (!e) return nullv;
            const int32_t idx = static_cast<int32_t>(as_int(args[idxArg]));
            if (idx < 0 || idx >= e->n) return nullv;
            if (e->a[idx].t == VT_NONE) return nullv;
            return owned_copy(e->a[idx]);
        }
        case QMIR_BI_ENV_SET:
        case QMIR_BI_ENV_UP_SET: {
            const bool up = (bi == QMIR_BI_ENV_UP_SET);
            const int32_t depth = up ? (argc >= 2 ? static_cast<int32_t>(as_int(args[1])) : 0) : 0;
            const int32_t idxArg = up ? 2 : 1;
            const int32_t valArg = up ? 3 : 2;
            V16 nonev;
            set_none(&nonev);
            if (argc <= valArg || args[0].t != VT_ENV || !args[0].u.p) return nonev;
            QotMirEnv* e = static_cast<QotMirEnv*>(args[0].u.p);
            for (int32_t d = 0; d < depth && e; ++d) e = e->parent;
            if (!e) return nonev;
            const int32_t idx = static_cast<int32_t>(as_int(args[idxArg]));
            if (idx < 0 || idx >= e->n) return nonev;
            V16 old = e->a[idx];
            e->a[idx] = owned_copy(args[valArg]);
            release_value(&old);
            return nonev;
        }
        case QMIR_BI_CLOSURE_NEW: {
            const int32_t fn = argc >= 1 ? static_cast<int32_t>(as_int(args[0])) : -1;
            void* envRaw = (argc >= 2 && args[1].t == VT_ENV) ? args[1].u.p : nullptr;
            V16 out;
            qotmir_heap_closure(&out, fn, envRaw);
            return out;
        }
        case QMIR_BI_DYN_CALL: {
            V16 outv;
            set_null(&outv);
            if (argc < 1 || args[0].t != VT_CLOSURE || !args[0].u.p) {
                std::fprintf(stderr, "[错误] [2013] 不可调用\n");
                std::exit(3);
            }
            const QotMirClosure* c = static_cast<const QotMirClosure*>(args[0].u.p);
            V16 ret;
            set_null(&ret);
            invoke_fn_index(c->fn, &ret, argc > 1 ? &args[1] : nullptr, argc - 1, c->env);
            return ret;
        }
        case QMIR_BI_OBJ_NEW: {
            const int32_t tid = argc >= 1 ? static_cast<int32_t>(as_int(args[0])) : -1;
            V16 nullv;
            set_null(&nullv);
            if (tid < 0 || static_cast<size_t>(tid) >= g_classes.size()) return nullv;
            const int32_t nf = g_classes[static_cast<size_t>(tid)].nfields;
            V16 out;
            qotmir_heap_obj(&out, tid, nf);
            if (out.u.p) {
                QotMirObj* o = static_cast<QotMirObj*>(out.u.p);
                for (int32_t i = 0; i < nf; ++i) {
                    o->a[i].t = VT_NULL;
                    o->a[i].u.p = nullptr;
                }
            }
            return out;
        }
        case QMIR_BI_OBJ_GET: {
            V16 nullv;
            set_null(&nullv);
            if (argc < 2 || args[0].t != VT_OBJ || !args[0].u.p) return nullv;
            const QotMirObj* o = static_cast<const QotMirObj*>(args[0].u.p);
            if (o->tid < 0 || static_cast<size_t>(o->tid) >= g_classes.size()) return nullv;
            const ClassMeta& cm = g_classes[static_cast<size_t>(o->tid)];
            const int32_t fid = static_cast<int32_t>(as_int(args[1]));
            if (fid < 0 || static_cast<size_t>(fid) >= cm.foff.size()) return nullv;
            const int32_t off = cm.foff[static_cast<size_t>(fid)];
            if (off < 0 || off >= cm.nfields) return nullv;
            return owned_copy(o->a[off]);
        }
        case QMIR_BI_OBJ_SET: {
            if (argc < 3 || args[0].t != VT_OBJ || !args[0].u.p) {
                V16 nonev;
                set_none(&nonev);
                return nonev;
            }
            QotMirObj* o = static_cast<QotMirObj*>(args[0].u.p);
            if (o->tid >= 0 && static_cast<size_t>(o->tid) < g_classes.size()) {
                const ClassMeta& cm = g_classes[static_cast<size_t>(o->tid)];
                const int32_t fid = static_cast<int32_t>(as_int(args[1]));
                if (fid >= 0 && static_cast<size_t>(fid) < cm.foff.size()) {
                    const int32_t off = cm.foff[static_cast<size_t>(fid)];
                    if (off >= 0 && off < cm.nfields) {
                        V16 old = o->a[off];
                        o->a[off] = owned_copy(args[2]);
                        release_value(&old);
                    }
                }
            }
            V16 nonev;
            set_none(&nonev);
            return nonev;
        }
        case QMIR_BI_NONE_VAL: {
            V16 nv;
            set_none(&nv);
            return nv;
        }
        case QMIR_BI_LOGIC_OP: {
            // VM 定价：数值 × 数值 的 && / || 落入 binary default → null；
            // 任一侧非数值（bool/string/...）走 qotrt_truthy_str 合取返回 bool。
            V16 r;
            if (argc < 3) {
                set_null(&r);
                return r;
            }
            const V16& l = args[1];
            const V16& rv = args[2];
            const bool ln = (l.t == VT_INT || l.t == VT_NUM);
            const bool rn = (rv.t == VT_INT || rv.t == VT_NUM);
            if (ln && rn) {
                set_null(&r);
                return r;
            }
            const bool lb = qotrt_truthy_str(const_cast<V16*>(&l)) != nullptr;
            const bool rb = qotrt_truthy_str(const_cast<V16*>(&rv)) != nullptr;
            const int op = static_cast<int>(as_int(args[0]));
            set_bool(&r, op == 13 ? (lb && rb) : (lb || rb));
            return r;
        }
        case QMIR_BI_METHOD_CALL: {
            // 统一所有权：callee 消费传入的实参引用；下方回调前先建立自有引用。
            V16 nullv;
            set_null(&nullv);
            if (argc < 3) return nullv;
            if (args[0].t == VT_OBJ && args[0].u.p) {
                const int32_t tid = static_cast<QotMirObj*>(args[0].u.p)->tid;
                const int32_t mid = static_cast<int32_t>(as_int(args[1]));
                const int32_t fn = class_fn_index(tid, mid);
                if (fn < 0) return nullv;
                std::vector<V16> callArgs;
                callArgs.reserve(static_cast<size_t>(argc - 2));
                callArgs.push_back(args[0]);
                for (int i = 3; i < argc; ++i) callArgs.push_back(args[i]);
                V16 ret;
                set_null(&ret);
                invoke_fn_index(fn, &ret, callArgs.data(), static_cast<int32_t>(callArgs.size()),
                                nullptr);
                return ret;
            }
            // 非对象接收者：旧「receiver 前置 → 同名函数/内建调用」定价。
            int32_t nlen = 0;
            const char* nm = as_str_data(args[2], &nlen);
            std::string name(nm, static_cast<size_t>(nlen));
            if (name.empty() || !qotmir_builtin_exists(name.c_str())) return nullv;
            std::vector<V16> callArgs;
            callArgs.reserve(static_cast<size_t>(argc - 2));
            callArgs.push_back(args[0]);
            for (int i = 3; i < argc; ++i) callArgs.push_back(args[i]);
            for (V16& ca : callArgs) qotmir_retain(&ca);
            V16 ret;
            set_null(&ret);
            qotmir_builtin_by_name(name.c_str(), &ret,
                                   callArgs.empty() ? nullptr : callArgs.data(),
                                   static_cast<int>(callArgs.size()));
            for (V16& ca : callArgs) qotmir_release(&ca);
            return ret;
        }
        default:
            return V16();
    }
}

}  // namespace

extern "C" {

void qotmir_const_none(void* out) { set_none(asv(out)); }
void qotmir_const_null(void* out) { set_null(asv(out)); }
void qotmir_const_int(void* out, long long v) { set_int(asv(out), v); }
void qotmir_const_num(void* out, double v) { set_num(asv(out), v); }
void qotmir_const_bool(void* out, int b) { set_bool(asv(out), b != 0); }
void qotmir_const_str(void* out, const char* s, long long len) {
    qotmir_heap_const_str(out, s, len);
}

// qotrt_fmod_ 的逐位等价内联（整数快路径 + -0.0 保号 + b==0→0）。
static inline double mirFmod(double a, double b) {
    if (b != 0.0) {
        if (a >= -2147483647.0 && a <= 2147483647.0 &&
            b >= -2147483647.0 && b <= 2147483647.0) {
            const int ia = static_cast<int>(a);
            const int ib = static_cast<int>(b);
            if (static_cast<double>(ia) == a && static_cast<double>(ib) == b) {
                const int r = ia % ib;
                if (r == 0 && std::signbit(a)) return -0.0;
                return static_cast<double>(r);
            }
        }
        return std::fmod(a, b);
    }
    return 0.0;
}

void qotmir_arith(int op, const void* l, const void* r, void* out) {
    V16* lv = const_cast<V16*>(asv(l));
    V16* rv = const_cast<V16*>(asv(r));
    V16* ov = asv(out);
    // 唯一眼见的 int⊕int 快路径：与 qotrt_arith 的 i64 分支逐位一致
    // （+ - * 溢出落回 double 提升，% 走 i64 且 b==0/-1 特判，比较走精确 i64）。
    if (lv->t == VT_INT && rv->t == VT_INT) {
        const long long a = lv->u.i, b = rv->u.i;
        long long res = 0;
        switch (op) {
            case 1:
                if (!__builtin_add_overflow(a, b, &res)) { set_int(ov, res); return; }
                break;
            case 2:
                if (!__builtin_sub_overflow(a, b, &res)) { set_int(ov, res); return; }
                break;
            case 3:
                if (!__builtin_mul_overflow(a, b, &res)) { set_int(ov, res); return; }
                break;
            case 5:
                if (b == 0) { set_num(ov, 0.0); return; }
                if (b == -1) { set_int(ov, 0); return; }
                set_int(ov, a % b);
                return;
            case 7: set_bool(ov, a > b); return;
            case 8: set_bool(ov, a < b); return;
            case 9: set_bool(ov, a >= b); return;
            case 10: set_bool(ov, a <= b); return;
            case 11: set_bool(ov, a == b); return;
            case 12: set_bool(ov, a != b); return;
            default: break;
        }
    }
    // num-like（VT_INT/VT_NUM）双操作数 fast path：与 qotrt_arith 的 double 路径
    // 逐位一致（含 ops 4/5/6 的 fdiv/fmod/pow 口径；op 13/14 命中 num 路径得 null）。
    {
        const bool ln = (lv->t == VT_NUM || lv->t == VT_INT);
        const bool rn = (rv->t == VT_NUM || rv->t == VT_INT);
        if (ln && rn) {
            const double a = lv->t == VT_INT ? static_cast<double>(lv->u.i) : lv->u.d;
            const double b = rv->t == VT_INT ? static_cast<double>(rv->u.i) : rv->u.d;
            switch (op) {
                case 1: set_num(ov, a + b); return;
                case 2: set_num(ov, a - b); return;
                case 3: set_num(ov, a * b); return;
                case 4: set_num(ov, b != 0.0 ? a / b : 0.0); return;
                case 5: set_num(ov, mirFmod(a, b)); return;
                case 6: set_num(ov, std::pow(a, b)); return;
                case 7: set_bool(ov, a > b); return;
                case 8: set_bool(ov, a < b); return;
                case 9: set_bool(ov, a >= b); return;
                case 10: set_bool(ov, a <= b); return;
                case 11: set_bool(ov, a == b); return;
                case 12: set_bool(ov, a != b); return;
                default: set_null(ov); return;
            }
        }
    }
    // bool 参与的 == / != 快路径（与 qotrt_arith op 11/12 的 BOOL 分支一致）。
    if ((op == 11 || op == 12) &&
        (lv->t == VT_BOOL || lv->t == VT_NUM || lv->t == VT_INT) &&
        (rv->t == VT_BOOL || rv->t == VT_NUM || rv->t == VT_INT)) {
        auto dval = [](const V16* v) -> double {
            if (v->t == VT_INT) return static_cast<double>(v->u.i);
            return v->u.d;
        };
        bool res;
        if (lv->t == VT_BOOL || rv->t == VT_BOOL)
            res = (dval(lv) != 0.0) == (dval(rv) != 0.0);
        else
            res = dval(lv) == dval(rv);
        if (op == 12) res = !res;
        set_bool(ov, res);
        return;
    }
    // str + str 直连托管堆拼接：与 qotrt_arith(1, STR, STR) 逐字节一致
    // （均读 QStr::s/len，单次精确分配，免 qotrt_strcat_ss 临时 + heap_adopt 复制）。
    if (op == 1 && lv->t == VT_STR && rv->t == VT_STR) {
        qotmir_heap_strcat(out, l, r);
        return;
    }
    // 对象协议方法：算术五则 + 比较（__eq__/__ne__/__lt__/__le__/__gt__/__ge__）。
    auto proto_mid = [op]() -> int32_t {
        switch (op) {
            case 1: return QMIR_PMID_ADD;
            case 2: return QMIR_PMID_SUB;
            case 3: return QMIR_PMID_MUL;
            case 4: return QMIR_PMID_DIV;
            case 5: return QMIR_PMID_MOD;
            case 7: return QMIR_PMID_GT;
            case 8: return QMIR_PMID_LT;
            case 9: return QMIR_PMID_GE;
            case 10: return QMIR_PMID_LE;
            case 11: return QMIR_PMID_EQ;
            case 12: return QMIR_PMID_NE;
            default: return -1;
        }
    };
    const int32_t pm = proto_mid();
    if (pm >= 0 && ((lv->t == VT_OBJ && lv->u.p) || (rv->t == VT_OBJ && rv->u.p))) {
        const int32_t tid = lv->t == VT_OBJ && lv->u.p
                                ? static_cast<QotMirObj*>(lv->u.p)->tid
                                : static_cast<QotMirObj*>(rv->u.p)->tid;
        V16 callArgs[2] = {*lv, *rv};
        V16 ret;
        if (invoke_proto(tid, pm, callArgs, 2, &ret)) {
            *ov = ret;
            return;
        }
        // != 未定义 __ne__ 时回落 __eq__ 取反（旧口径）。
        if (op == 12 && invoke_proto(tid, QMIR_PMID_EQ, callArgs, 2, &ret)) {
            const bool truth = qotmir_truthy(&ret) != 0;
            release_value(&ret);
            set_bool(ov, !truth);
            return;
        }
    }
    // 字符串拼接遇到带 __to_str 的对象：先按协议转字符串。
    if (op == 1 && (lv->t == VT_STR || lv->t == VT_OBJ) &&
        (rv->t == VT_STR || rv->t == VT_OBJ || rv->t == VT_NUM || rv->t == VT_INT ||
         rv->t == VT_BOOL || rv->t == VT_NULL || rv->t == VT_NONE)) {
        const bool hasObj = lv->t == VT_OBJ || rv->t == VT_OBJ;
        if (hasObj && (lv->t == VT_STR || rv->t == VT_STR)) {
            V16 cl = *lv, cr = *rv;
            bool ownedL = false, ownedR = false;
            if (cl.t == VT_OBJ && cl.u.p) {
                V16 s;
                if (obj_to_str(cl, &s)) { cl = s; ownedL = true; }
            }
            if (cr.t == VT_OBJ && cr.u.p) {
                V16 s;
                if (obj_to_str(cr, &s)) { cr = s; ownedR = true; }
            }
            qotrt_arith(1, &cl, &cr, ov);
            if (ownedL) release_value(&cl);
            if (ownedR) release_value(&cr);
            if (qotmir_heap_is_managed(ov)) qotmir_retain(ov);
            else qotmir_heap_adopt(ov);
            return;
        }
    }
    qotrt_arith(op, lv, rv, ov);
    if (qotmir_heap_is_managed(out)) qotmir_retain(out);
    else qotmir_heap_adopt(out);
}
void qotmir_unary(int op, const void* a, void* out) {
    qotrt_unary(op, const_cast<V16*>(asv(a)), asv(out));
    if (qotmir_heap_is_managed(out)) qotmir_retain(out);
    else qotmir_heap_adopt(out);
}
void qotmir_index_get(const void* c, const void* idx, void* out) {
    qotrt_index_get(const_cast<V16*>(asv(c)), const_cast<V16*>(asv(idx)), asv(out));
    if (qotmir_heap_is_managed(out)) qotmir_retain(out);
    else qotmir_heap_adopt(out);
}
void qotmir_index_set(const void* c, const void* idx, const void* val) {
    V16* cv = const_cast<V16*>(asv(c));
    if (cv->t == VT_DICT) qotmir_heap_dict_set(cv, idx, val);
    else qotrt_index_set(cv, const_cast<V16*>(asv(idx)), const_cast<V16*>(asv(val)));
}
int qotmir_truthy(const void* v) {
    // 与 qotrt_truthy_str 逐分支一致的内联快路径（标量最常见的 tag 不再外联）。
    const V16* x = asv(v);
    switch (x->t) {
        case VT_NONE:
        case VT_NULL:
            return 0;
        case VT_BOOL:
        case VT_NUM:
            return x->u.d != 0.0 ? 1 : 0;
        case VT_INT:
            return x->u.i != 0 ? 1 : 0;
        case VT_STR:
            return static_cast<const QotMirStr*>(x->u.p)->len > 0 ? 1 : 0;
        case VT_ARR:
            return static_cast<const QotMirArr*>(x->u.p)->len > 0 ? 1 : 0;
        case VT_DICT:
            return static_cast<const QotMirDict*>(x->u.p)->size > 0 ? 1 : 0;
        default:
            return 1;
    }
}
static void qotmir_builtin_generic(int bi, void* out, const void* args, int argc) {
    V16* a = const_cast<V16*>(asv(args));
    const int n = argc < 64 ? argc : 64;
    bool transfer[64];
    for (int i = 0; i < n; ++i) transfer[i] = false;
    V16 r = call_builtin_ret(bi, a, n, transfer);
    for (int i = 0; i < n; ++i)
        if (!transfer[i]) release_arg(a[i]);
    if (out) *asv(out) = r;
}

void qotmir_builtin(int bi, void* out, const void* args, int argc) {
    V16* a = const_cast<V16*>(asv(args));
    const int n = argc < 64 ? argc : 64;
    // 热内建直分派（第 10 轮）：bit_* / glen[len] / push / output 走直连快路径，
    // 其余落通用分派；标量实参不再进 qotmir_release 外联调用。
    switch (bi) {
        case QMIR_BI_OUTPUT: {
            qotrt_output(a, argc);
            for (int i = 0; i < argc; ++i) release_arg(a[i]);
            if (out) set_null(asv(out));
            return;
        }
        case QMIR_BI_PUSH: {
            // 热内建 arr_push 直连托管数组：MIR Retain 提供的实参所有权按值转入数组。
            if (n >= 2 && a[0].t == VT_ARR) {
                for (int i = 1; i < n; ++i) qotmir_heap_arr_push(&a[0], &a[i]);
                release_arg(a[0]);
                if (out) set_bool(asv(out), true);
                return;
            }
            break;
        }
        case QMIR_BI_BIT_AND:
        case QMIR_BI_BIT_OR:
        case QMIR_BI_BIT_XOR:
        case QMIR_BI_BIT_SHL:
        case QMIR_BI_BIT_SHR: {
            // 位运算（VT_INT 快路径，与 qotrt_bit_* 的 qotrt_prim_i64 逐位一致）。
            if (n >= 2 && a[0].t == VT_INT && a[1].t == VT_INT) {
                const long long x = a[0].u.i, y = a[1].u.i;
                long long z = 0;
                bool fail = false;
                switch (bi) {
                    case QMIR_BI_BIT_AND: z = x & y; break;
                    case QMIR_BI_BIT_OR:  z = x | y; break;
                    case QMIR_BI_BIT_XOR: z = x ^ y; break;
                    case QMIR_BI_BIT_SHL:
                        if (y < 0 || y > 63) fail = true;
                        else z = static_cast<long long>(static_cast<uint64_t>(x) << static_cast<unsigned>(y));
                        break;
                    case QMIR_BI_BIT_SHR:
                        if (y < 0 || y > 63) fail = true;
                        else z = x >> static_cast<unsigned>(y);
                        break;
                    default: break;
                }
                for (int i = 0; i < n; ++i) release_arg(a[i]);
                if (out) {
                    if (fail) set_num(asv(out), -1.0);
                    else set_int(asv(out), z);
                }
                return;
            }
            break;
        }
        case QMIR_BI_BIT_NOT: {
            if (n >= 1 && a[0].t == VT_INT) {
                const long long z = ~a[0].u.i;
                for (int i = 0; i < n; ++i) release_arg(a[i]);
                if (out) set_int(asv(out), z);
                return;
            }
            break;
        }
        case QMIR_BI_GLEN:
        case QMIR_BI_LEN: {
            // 与 qotrt_glen 一致：STR/ARR/DICT 取长度（i64），其余 0。
            if (n >= 1) {
                long long r = 0;
                if (a[0].t == VT_ARR) r = static_cast<QotMirArr*>(a[0].u.p)->len;
                else if (a[0].t == VT_STR) r = static_cast<QotMirStr*>(a[0].u.p)->len;
                else if (a[0].t == VT_DICT) r = static_cast<QotMirDict*>(a[0].u.p)->size;
                for (int i = 0; i < n; ++i) release_arg(a[i]);
                if (out) set_int(asv(out), r);
                return;
            }
            break;
        }
        default: break;
    }
    qotmir_builtin_generic(bi, out, args, argc);
}

// 热内建 str_slice 直连托管堆：STR + 整数/数值下标时与 qotrt_str_slice 逐字节一致，
// 1 字符/空串命中静态驻留（零分配）；被调仅借用实参，故直接消费调用方 MIR Retain。
static int g_bi_str_slice = -2;
static int g_bi_str_byte_at = -2;
static int g_bi_str_len = -2;
static int g_bi_arr_push = -2;
static bool fast_str_slice(void* out, V16* a, int argc) {
    if (g_bi_str_slice == -2) g_bi_str_slice = qotmir_builtin_id("str_slice");
    if (argc < 3 || !a || a[0].t != VT_STR || !a[0].u.p ||
        (a[1].t != VT_INT && a[1].t != VT_NUM) ||
        (a[2].t != VT_INT && a[2].t != VT_NUM))
        return false;
    const QotMirStr* q = static_cast<const QotMirStr*>(a[0].u.p);
    auto to_i64 = [](const V16& v) -> int64_t {
        return v.t == VT_INT ? v.u.i : static_cast<int64_t>(v.u.d);
    };
    int64_t from = to_i64(a[1]), to = to_i64(a[2]);
    const int64_t len = q->len;
    if (from < 0) from = 0;
    if (to > len) to = len;
    if (from >= to) qotmir_heap_str(out, "", 0);
    else qotmir_heap_str(out, q->s + from, static_cast<long long>(to - from));
    return true;
}

// 热内建 str_byte_at / str_len（第 10 轮）：与 qotrt_str_byte_at / qotrt_str_len
// 在 STR + 数值下标（/ STR）形状逐字节一致；仅借用实参，调用方 MIR Retain 由
// ArgsReleaser 消费。非 STR 或非数值下标走通用路径。
static bool fast_str_byte_at(void* out, V16* a, int argc) {
    if (g_bi_str_byte_at == -2) g_bi_str_byte_at = qotmir_builtin_id("str_byte_at");
    if (argc < 2 || !a || a[0].t != VT_STR || !a[0].u.p) return false;
    int64_t idx = 0;
    if (a[1].t == VT_INT) {
        idx = a[1].u.i;
    } else if (a[1].t == VT_NUM || a[1].t == VT_BOOL) {
        const double d = a[1].u.d;
        if (!(d >= -9.2e18 && d <= 9.2e18)) {
            if (out) set_num(asv(out), -1.0);
            return true;
        }
        idx = static_cast<int64_t>(d);
    } else {
        return false;
    }
    const QotMirStr* q = static_cast<const QotMirStr*>(a[0].u.p);
    const double r = (idx >= 0 && idx < q->len)
                         ? static_cast<double>(static_cast<unsigned char>(q->s[idx]))
                         : -1.0;
    if (out) set_num(asv(out), r);
    return true;
}

static bool fast_str_len(void* out, V16* a, int argc) {
    if (g_bi_str_len == -2) g_bi_str_len = qotmir_builtin_id("str_len");
    if (argc < 1 || !a || a[0].t != VT_STR || !a[0].u.p) return false;
    if (out) set_int(asv(out), static_cast<long long>(static_cast<const QotMirStr*>(a[0].u.p)->len));
    return true;
}

// 热内建 arr_push（by-name）：与 qotrt_bi_arr_push 逐字节一致（返回新长度 INT /
// 参数非法 NUM(-1)）；值实参所有权转入数组（不释放），容器/多余实参消费调用方
// MIR Retain。
static bool fast_arr_push(void* out, V16* a, int argc) {
    if (g_bi_arr_push == -2) g_bi_arr_push = qotmir_builtin_id("arr_push");
    if (argc < 2 || !a || a[0].t != VT_ARR || !a[0].u.p) return false;
    QotMirArr* arr = static_cast<QotMirArr*>(a[0].u.p);
    if (arr->len >= arr->cap) {
        int32_t nc = arr->cap > 0 ? arr->cap * 2 : 4;
        V16* na = static_cast<V16*>(qotrt_xalloc(sizeof(V16) * static_cast<size_t>(nc)));
        if (arr->len > 0)
            std::memcpy(na, arr->a, sizeof(V16) * static_cast<size_t>(arr->len));
        if (arr->a) qotrt_xfree(arr->a, sizeof(V16) * static_cast<size_t>(arr->cap));
        arr->a = na;
        arr->cap = nc;
    }
    arr->a[arr->len++] = a[1];
    release_arg(a[0]);
    for (int i = 2; i < argc; ++i) release_arg(a[i]);
    if (out) set_int(asv(out), arr->len);
    return true;
}

// ---- 统一高阶数组内建宿主路径（解释器与 QBE 共用；协议排序/RAII 清理）----
static int g_bi_arr_map = -2, g_bi_arr_filter = -2, g_bi_arr_reduce = -2;
static int g_bi_arr_sort_by = -2, g_bi_arr_sort = -2;

struct OwnedV16 {
    V16 v{};
    bool owns = false;
    ~OwnedV16() {
        if (owns) release_value(&v);
    }
    void set(V16 nv) {
        if (owns) release_value(&v);
        v = nv;
        owns = true;
    }
    V16 take() {
        V16 r = v;
        owns = false;
        v = V16{};
        return r;
    }
    void clear() {
        if (owns) release_value(&v);
        owns = false;
        v = V16{};
    }
};

int numRank(const V16& v) {
    if (v.t == VT_INT || v.t == VT_NUM || v.t == VT_BOOL) return 0;
    if (v.t == VT_STR) return 1;
    return 2;
}
double rankNum(const V16& v) {
    if (v.t == VT_INT) return static_cast<double>(v.u.i);
    if (v.t == VT_BOOL) return v.u.d;
    return v.u.d;
}
bool lessV16(const V16& a, const V16& b) {
    const int ra = numRank(a), rb = numRank(b);
    if (ra != rb) return ra < rb;
    if (ra == 0) {
        if (a.t == VT_INT && b.t == VT_INT) return a.u.i < b.u.i;
        return rankNum(a) < rankNum(b);
    }
    if (ra == 1) {
        const QotMirStr* x = static_cast<const QotMirStr*>(a.u.p);
        const QotMirStr* y = static_cast<const QotMirStr*>(b.u.p);
        if (!x || !y) return false;
        const int32_t n = x->len < y->len ? x->len : y->len;
        const int c = n > 0 ? std::memcmp(x->s, y->s, static_cast<size_t>(n)) : 0;
        if (c != 0) return c < 0;
        return x->len < y->len;
    }
    if (a.t == VT_OBJ && a.u.p) {
        const int32_t tid = static_cast<const QotMirObj*>(a.u.p)->tid;
        V16 callArgs[2] = {a, b};
        V16 ret;
        if (invoke_proto(tid, QMIR_PMID_LT, callArgs, 2, &ret)) {
            const bool r = qotmir_truthy(&ret) != 0;
            release_value(&ret);
            return r;
        }
    }
    return false;
}

bool fast_closure_id_match(int id) {
    if (g_bi_arr_map == -2) {
        g_bi_arr_map = qotmir_builtin_id("arr_map");
        g_bi_arr_filter = qotmir_builtin_id("arr_filter");
        g_bi_arr_reduce = qotmir_builtin_id("arr_reduce");
        g_bi_arr_sort_by = qotmir_builtin_id("arr_sort_by");
        g_bi_arr_sort = qotmir_builtin_id("arr_sort");
    }
    return id == g_bi_arr_map || id == g_bi_arr_filter || id == g_bi_arr_reduce ||
           id == g_bi_arr_sort_by || id == g_bi_arr_sort;
}

bool fast_closure_builtin(int id, V16* a, int argc, V16* out) {
    if (g_bi_arr_map == -2) (void)fast_closure_id_match(-1);
    const bool isMap = id == g_bi_arr_map, isFilter = id == g_bi_arr_filter;
    const bool isReduce = id == g_bi_arr_reduce, isSortBy = id == g_bi_arr_sort_by;
    const bool isSort = id == g_bi_arr_sort;
    if (!isMap && !isFilter && !isReduce && !isSortBy && !isSort) return false;
    // QBE longjmp 路径跳过 C++ 析构：注册托管临时量/转移引用到展开清理栈，
    // 由 TryEnter landing 的 after_enter 统一释放（解释器走 C++ 栈展开/RAll 不需要）。
    const bool qbeMode = (g_hook == nullptr);
    const size_t umark = g_unwind_refs.size();
    UnwindScope uscope(umark);
    if (qbeMode && a) {
        for (int i = 0; i < argc; ++i)
            if (is_heap_tag(a[i].t)) unwind_push_ref(a[i]);
    }
    auto setOutNull = [&]() { if (out) set_null(out); else { V16 t; set_null(&t); } };
    auto setOutBool = [&](bool b) {
        if (out) set_bool(out, b);
        else { V16 t; set_bool(&t, b); }
    };
    if (isSort) {
        if (argc < 1 || !a || a[0].t != VT_ARR || !a[0].u.p) { setOutBool(false); return true; }
        QotMirArr* arr = static_cast<QotMirArr*>(a[0].u.p);
        if (arr->len > 1) {
            std::vector<int32_t> order(static_cast<size_t>(arr->len));
            for (int32_t i = 0; i < arr->len; ++i) order[static_cast<size_t>(i)] = i;
            std::stable_sort(order.begin(), order.end(), [&](int32_t i, int32_t j) {
                return lessV16(arr->a[static_cast<size_t>(i)], arr->a[static_cast<size_t>(j)]);
            });
            std::vector<V16> vals(static_cast<size_t>(arr->len));
            for (int32_t i = 0; i < arr->len; ++i)
                vals[static_cast<size_t>(i)] = arr->a[static_cast<size_t>(order[static_cast<size_t>(i)])];
            for (int32_t i = 0; i < arr->len; ++i)
                arr->a[static_cast<size_t>(i)] = vals[static_cast<size_t>(i)];
        }
        setOutBool(true);
        return true;
    }
    if (argc < 2 || !a || a[0].t != VT_ARR || !a[0].u.p || a[1].t != VT_CLOSURE ||
        !a[1].u.p) {
        if (isSortBy) setOutBool(false);
        else setOutNull();
        return true;
    }
    QotMirArr* arr = static_cast<QotMirArr*>(a[0].u.p);
    const QotMirClosure* clo = static_cast<const QotMirClosure*>(a[1].u.p);
    auto callClo = [&](V16* args, int32_t nargs, V16* ret) {
        set_null(ret);
        invoke_fn_index(clo->fn, ret, args, nargs, clo->env);
        if (is_heap_tag(ret->t) && !qotmir_heap_is_managed(ret)) qotmir_heap_adopt(ret);
    };
    if (isMap) {
        V16 res{};
        qotmir_heap_arr(&res, arr->len > 4 ? arr->len : 4);
        OwnedV16 guard;
        guard.set(res);
        if (qbeMode) unwind_push_ref(res);
        for (int32_t i = 0; i < arr->len; ++i) {
            V16 elem = arr->a[static_cast<size_t>(i)];
            V16 r{};
            callClo(&elem, 1, &r);
            qotmir_heap_arr_set(&guard.v, i, &r);  // 所有权转入结果数组
        }
        if (out) *out = guard.take();
        else guard.clear();
        return true;
    }
    if (isFilter) {
        V16 res{};
        qotmir_heap_arr(&res, arr->len > 4 ? arr->len : 4);
        OwnedV16 guard;
        guard.set(res);
        if (qbeMode) unwind_push_ref(res);
        int32_t j = 0;
        for (int32_t i = 0; i < arr->len; ++i) {
            V16 elem = arr->a[static_cast<size_t>(i)];
            V16 keep{};
            callClo(&elem, 1, &keep);
            const bool t = qotmir_truthy(&keep) != 0;
            release_value(&keep);
            if (t) {
                V16 cp = owned_copy(elem);
                qotmir_heap_arr_set(&guard.v, j++, &cp);
            }
        }
        if (out) *out = guard.take();
        else guard.clear();
        return true;
    }
    if (isReduce) {
        if (argc < 3) { setOutNull(); return true; }
        OwnedV16 acc;
        acc.set(owned_copy(a[2]));
        size_t accRec = g_unwind_refs.size();
        if (qbeMode) unwind_push_ref(acc.v);
        for (int32_t i = 0; i < arr->len; ++i) {
            V16 pair[2] = {acc.v, arr->a[static_cast<size_t>(i)]};
            V16 r{};
            callClo(pair, 2, &r);
            acc.set(r);
            if (qbeMode && accRec < g_unwind_refs.size())
                g_unwind_refs[accRec] = acc.v;
        }
        if (out) *out = acc.take();
        else acc.clear();
        return true;
    }
    // arr_sort_by
    if (arr->len <= 1) {
        setOutBool(true);
        return true;
    }
    const int32_t n = arr->len;
    std::vector<V16> keys(static_cast<size_t>(n));
    struct KeysGuard {
        std::vector<V16>* k;
        ~KeysGuard() {
            for (V16& v : *k) release_value(&v);
        }
    } kg{&keys};
    for (int32_t i = 0; i < n; ++i) {
        V16 elem = arr->a[static_cast<size_t>(i)];
        keys[static_cast<size_t>(i)] = V16{};
        callClo(&elem, 1, &keys[static_cast<size_t>(i)]);
        if (qbeMode && is_heap_tag(keys[static_cast<size_t>(i)].t))
            unwind_push_ref(keys[static_cast<size_t>(i)]);
    }
    std::vector<int32_t> order(static_cast<size_t>(n));
    for (int32_t i = 0; i < n; ++i) order[static_cast<size_t>(i)] = i;
    std::stable_sort(order.begin(), order.end(), [&](int32_t i, int32_t j) {
        return lessV16(keys[static_cast<size_t>(i)], keys[static_cast<size_t>(j)]);
    });
    std::vector<V16> vals(static_cast<size_t>(n));
    for (int32_t i = 0; i < n; ++i)
        vals[static_cast<size_t>(i)] = arr->a[static_cast<size_t>(order[static_cast<size_t>(i)])];
    for (int32_t i = 0; i < n; ++i) arr->a[i] = vals[static_cast<size_t>(i)];
    setOutBool(true);
    return true;
}

void qotmir_builtin_by_id(int id, void* out, const void* args, int argc) {
    V16* a = const_cast<V16*>(asv(args));
    const int n = argc < 64 ? argc : 64;
    struct ArgsReleaser {
        V16* p;
        int cnt;
        ~ArgsReleaser() {
            for (int i = 0; i < cnt; ++i) release_arg(p[i]);
        }
    };
    if (g_bi_str_slice == -2) {
        g_bi_str_slice = qotmir_builtin_id("str_slice");
        g_bi_str_byte_at = qotmir_builtin_id("str_byte_at");
        g_bi_str_len = qotmir_builtin_id("str_len");
        g_bi_arr_push = qotmir_builtin_id("arr_push");
    }
    if (id == g_bi_str_slice && fast_str_slice(out, a, argc)) {
        ArgsReleaser rel{a, n};
        return;
    }
    if (id == g_bi_str_byte_at && fast_str_byte_at(out, a, argc)) {
        ArgsReleaser rel{a, n};
        return;
    }
    if (id == g_bi_str_len && fast_str_len(out, a, argc)) {
        ArgsReleaser rel{a, n};
        return;
    }
    if (id == g_bi_arr_push && fast_arr_push(out, a, argc)) {
        return;  // fast_arr_push 自行处置各实参所有权
    }
    if (fast_closure_id_match(id)) {
        // 快路径借用实参、结果自持新引用：消费 MIR Call 转移来的实参引用
        // （C++ 异常由 RAII 归还；QBE longjmp 由展开清理栈归还）。
        ArgsReleaser rel{a, n};
        (void)fast_closure_builtin(id, a, n, out ? asv(out) : nullptr);
        return;
    }
    // 通用 BY_NAME 路径：载体内建可能把实参直接转入既有容器（容器继承一份引用），
    // 也可能只借用；保持「调用前 +1 / 调用后 -1」净零，由调用方自身的临时量
    // 清理与容器转移共同保持所有权守恒（旧协议，已由语料/标准库回归钉住）。
    for (int i = 0; i < n; ++i) {
        if (is_heap_tag(a[i].t)) qotmir_retain(&a[i]);
    }
    V16 r;
    set_none(&r);
    if (!qotmir_builtin_raw_by_id(id, &r, args, n)) {
        std::fprintf(stderr, "[错误] [4000] QOT-MIR 内建分派失败: id=%d\n", id);
        std::exit(3);
    }
    if (out) {
        if (qotmir_heap_is_managed(&r)) qotmir_retain(&r);
        else qotmir_heap_adopt(&r);  // 原地采纳（adoptResult 按值传参会丢弃改写）
        *asv(out) = r;
    } else {
        qotmir_release(&r);
    }
    for (int i = 0; i < n; ++i) release_arg(a[i]);
}

void qotmir_builtin_by_name(const char* name, void* out, const void* args, int argc) {
    const int id = qotmir_builtin_id(name);
    if (id < 0) {
        std::fprintf(stderr, "[错误] [4000] QOT-MIR 未实现的内建: %s\n", name ? name : "(null)");
        std::exit(3);
    }
    qotmir_builtin_by_id(id, out, args, argc);
}

int qotmir_guard_tag(const void* vp, int tag) {
    const V16* v = asv(vp);
    return v && v->t == (uint8_t)tag ? 1 : 0;
}

long long qotmir_to_i64(const void* vp) {
    const V16* v = asv(vp);
    if (v->t == VT_INT) return v->u.i;
    if (v->t == VT_NUM) return static_cast<long long>(v->u.d);
    std::fprintf(stderr, "[错误] [%d] to_i64: 需要整数或数值\n", 2000);
    std::exit(3);
}
double qotmir_to_f64(const void* vp) {
    const V16* v = asv(vp);
    if (v->t == VT_INT) return static_cast<double>(v->u.i);
    if (v->t == VT_NUM) return v->u.d;
    std::fprintf(stderr, "[错误] [%d] to_f64: 需要数值\n", 2000);
    std::exit(3);
}
int qotmir_to_bool(const void* vp) { return qotmir_truthy(vp); }

// ---- checked scalar arithmetic ----
#define QMIR_CHECKED_INT(T, WIDTH, MAXV, MINV, FN, OP, OPSTR)                  \
    T FN(T a, T b) {                                                           \
        T r;                                                                   \
        if (__builtin_##OP##_overflow(a, b, &r)) {                             \
            qotrt_fail_native_overflow(OPSTR);                                 \
        }                                                                      \
        return r;                                                              \
    }
QMIR_CHECKED_INT(int, 32, 0x7fffffff, (-0x7fffffff - 1), qotmir_add_i32, add, "+")
QMIR_CHECKED_INT(int, 32, 0x7fffffff, (-0x7fffffff - 1), qotmir_sub_i32, sub, "-")
QMIR_CHECKED_INT(int, 32, 0x7fffffff, (-0x7fffffff - 1), qotmir_mul_i32, mul, "*")
QMIR_CHECKED_INT(long long, 64, 0, 0, qotmir_add_i64, add, "+")
QMIR_CHECKED_INT(long long, 64, 0, 0, qotmir_mul_i64, mul, "*")
#undef QMIR_CHECKED_INT

long long qotmir_sub_i64(long long a, long long b) {
    long long r = 0;
    if (__builtin_sub_overflow(a, b, &r)) qotrt_fail_native_overflow("-");
    return r;
}
int qotmir_rem_i32(int a, int b) {
    if (b == 0) {
        qotrt_fail_native_divzero("%");
        return 0;
    }
    if (a == (-2147483647 - 1) && b == -1) {
        qotrt_fail_native_overflow("%");
        return 0;
    }
    return a % b;
}
long long qotmir_rem_i64(long long a, long long b) {
    if (b == 0) {
        qotrt_fail_native_divzero("%");
        return 0;
    }
    if (a == (-9223372036854775807LL - 1) && b == -1) {
        qotrt_fail_native_overflow("%");
        return 0;
    }
    return a % b;
}
int qotmir_div_i32(int a, int b) {
    if (b == 0) {
        qotrt_fail_native_divzero("/");
        return 0;
    }
    if (a == (-2147483647 - 1) && b == -1) {
        qotrt_fail_native_overflow("/");
        return 0;
    }
    return a / b;
}
long long qotmir_div_i64(long long a, long long b) {
    if (b == 0) {
        qotrt_fail_native_divzero("/");
        return 0;
    }
    if (a == (-9223372036854775807LL - 1) && b == -1) {
        qotrt_fail_native_overflow("/");
        return 0;
    }
    return a / b;
}

// unsigned wrappers (checked overflow / div-by-zero)
unsigned qotmir_add_u32(unsigned a, unsigned b) {
    unsigned r = a + b;
    if (r < a) qotrt_fail_native_overflow("+");
    return r;
}
unsigned qotmir_sub_u32(unsigned a, unsigned b) {
    if (a < b) qotrt_fail_native_overflow("-");
    return a - b;
}
unsigned qotmir_mul_u32(unsigned a, unsigned b) {
    unsigned long long p = static_cast<unsigned long long>(a) * b;
    if (p > 0xffffffffULL) qotrt_fail_native_overflow("*");
    return static_cast<unsigned>(p);
}
unsigned qotmir_rem_u32(unsigned a, unsigned b) {
    if (b == 0) {
        qotrt_fail_native_divzero("%");
        return 0;
    }
    return a % b;
}
unsigned long long qotmir_add_u64(unsigned long long a, unsigned long long b) {
    unsigned long long r = a + b;
    if (r < a) qotrt_fail_native_overflow("+");
    return r;
}
unsigned long long qotmir_sub_u64(unsigned long long a, unsigned long long b) {
    if (a < b) qotrt_fail_native_overflow("-");
    return a - b;
}
unsigned long long qotmir_mul_u64(unsigned long long a, unsigned long long b) {
    if (a != 0 && b > ~0ULL / a) qotrt_fail_native_overflow("*");
    return a * b;
}
unsigned long long qotmir_rem_u64(unsigned long long a, unsigned long long b) {
    if (b == 0) {
        qotrt_fail_native_divzero("%");
        return 0;
    }
    return a % b;
}

void qotmir_trap_overflow(const char* op) { qotrt_fail_native_overflow(op); }

int qotmir_idiv_i32(int a, int b) {
    if (b == 0) { qotrt_fail_native_divzero("int_div"); return 0; }
    if (a == (-2147483647 - 1) && b == -1) { qotrt_fail_native_overflow("int_div"); return 0; }
    return a / b;
}
long long qotmir_idiv_i64(long long a, long long b) {
    if (b == 0) { qotrt_fail_native_divzero("int_div"); return 0; }
    if (a == (-9223372036854775807LL - 1) && b == -1) {
        qotrt_fail_native_overflow("int_div");
        return 0;
    }
    return a / b;
}
unsigned qotmir_idiv_u32(unsigned a, unsigned b) {
    if (b == 0) { qotrt_fail_native_divzero("int_div"); return 0; }
    return a / b;
}
unsigned long long qotmir_idiv_u64(unsigned long long a, unsigned long long b) {
    if (b == 0) { qotrt_fail_native_divzero("int_div"); return 0; }
    return a / b;
}
int qotmir_imod_i32(int a, int b) {
    if (b == 0) { qotrt_fail_native_divzero("int_mod"); return 0; }
    if (a == (-2147483647 - 1) && b == -1) { qotrt_fail_native_overflow("int_mod"); return 0; }
    return a % b;
}
long long qotmir_imod_i64(long long a, long long b) {
    if (b == 0) { qotrt_fail_native_divzero("int_mod"); return 0; }
    if (a == (-9223372036854775807LL - 1) && b == -1) {
        qotrt_fail_native_overflow("int_mod");
        return 0;
    }
    return a % b;
}
unsigned qotmir_imod_u32(unsigned a, unsigned b) {
    if (b == 0) { qotrt_fail_native_divzero("int_mod"); return 0; }
    return a % b;
}
unsigned long long qotmir_imod_u64(unsigned long long a, unsigned long long b) {
    if (b == 0) { qotrt_fail_native_divzero("int_mod"); return 0; }
    return a % b;
}
void qotmir_trap_divzero(const char* op) { qotrt_fail_native_divzero(op); }
void qotmir_unreachable(void) {
    std::fprintf(stderr, "[错误] [%d] 执行到不可达路径\n", 2000);
    std::exit(3);
}
double qotmir_pow_f64(double a, double b) { return std::pow(a, b); }

// ownership hooks（qotmir_retain/release/drop/trace/arena_push/arena_reset）
// 由 qotmir_heap.cpp 提供真实 RC + 侵入式分代 cycle GC 实现。

// ---- 异常着陆：与 qot_aot_runtime.h 的 QotrtLanding 逐位同布局 ----
struct QotMirLandingImpl {
    void* rip; void* rsp; void* rbp; void* rbx;
    void* r12; void* r13; void* r14; void* r15;
    QotMirLandingImpl* prev;
};
extern QotMirLandingImpl* qotrt_landings;  // C++ 链接（qotrt_lib.cpp 定义）
extern "C" __attribute__((noreturn, noinline)) void qot_ljmp(void* j, int v);
extern "C" void qotrt_throw(V16 v);
extern "C" V16 qotrt_thrown;

// qotmir_try_enter 用 x64 汇编实现（无自身栈帧、无 returns_twice）：
// 入口 rcx=landing；把 qotrt_landings 指向 landing，保存 RIP/RSP/callee-saved
// 到 landing（与 QotrtLanding 逐位一致），返回 0。qot_ljmp 恢复后 RAX=1、
// RSP/RIP 精确回到调用方 call 之后、callee-saved 全部还原，于是调用方看到的
// 就是一次普通调用返回 1；landing 退栈由调用方 TryLeave 完成。
// 这样直译器与 QBE 生成代码都不需要编译器 returns_twice 语义配合。
#if defined(__x86_64__) && defined(_WIN32)
// Win64 ABI 额外 callee-saved：RDI/RSI/XMM6-15（SysV 无）。手写 thunk 与 qot_ljmp
// 原先只恢复 RIP/RSP/RBP/RBX/R12-15，longjmp 回到调用方后 RDI/RSI/XMM6-15 仍是抛出
// 方的值，QBE 生成代码若把活跃指针/值放这些寄存器就在 catch 路径崩溃。修复：
// landing[0]=内部恢复桩 .Lqotmir_try_resume、landing[1]=进入 RSP+8（与常规 thunk
// 一致，qot_ljmp 的 push/ret 只用原返回地址槽作临时空间）、words[12..33] 存
// RDI/RSI/XMM6-15、words[34] 存调用方返回地址；恢复桩还原寄存器后跳回调用方（RAX=1）。
__asm__(
    ".globl qotmir_try_enter\n"
    "qotmir_try_enter:\n"
    "  movq qotrt_landings(%rip), %rax\n"
    "  movq %rax, 64(%rcx)\n"
    "  movq %rcx, qotrt_landings(%rip)\n"
    "  movq (%rsp), %rax\n"
    "  movq %rax, 272(%rcx)\n"
    "  leaq .Lqotmir_try_resume(%rip), %rax\n"
    "  movq %rax, 0(%rcx)\n"
    "  leaq 8(%rsp), %rax\n"
    "  movq %rax, 8(%rcx)\n"
    "  movq %rbp, 16(%rcx)\n"
    "  movq %rbx, 24(%rcx)\n"
    "  movq %r12, 32(%rcx)\n"
    "  movq %r13, 40(%rcx)\n"
    "  movq %r14, 48(%rcx)\n"
    "  movq %r15, 56(%rcx)\n"
    "  movq %rdi, 96(%rcx)\n"
    "  movq %rsi, 104(%rcx)\n"
    "  movdqu %xmm6, 112(%rcx)\n"
    "  movdqu %xmm7, 128(%rcx)\n"
    "  movdqu %xmm8, 144(%rcx)\n"
    "  movdqu %xmm9, 160(%rcx)\n"
    "  movdqu %xmm10, 176(%rcx)\n"
    "  movdqu %xmm11, 192(%rcx)\n"
    "  movdqu %xmm12, 208(%rcx)\n"
    "  movdqu %xmm13, 224(%rcx)\n"
    "  movdqu %xmm14, 240(%rcx)\n"
    "  movdqu %xmm15, 256(%rcx)\n"
    "  xorl %eax, %eax\n"
    "  ret\n"
    ".Lqotmir_try_resume:\n"
    "  movq qotrt_landings(%rip), %rcx\n"
    "  movq 272(%rcx), %rdx\n"
    "  movq 96(%rcx), %rdi\n"
    "  movq 104(%rcx), %rsi\n"
    "  movdqu 112(%rcx), %xmm6\n"
    "  movdqu 128(%rcx), %xmm7\n"
    "  movdqu 144(%rcx), %xmm8\n"
    "  movdqu 160(%rcx), %xmm9\n"
    "  movdqu 176(%rcx), %xmm10\n"
    "  movdqu 192(%rcx), %xmm11\n"
    "  movdqu 208(%rcx), %xmm12\n"
    "  movdqu 224(%rcx), %xmm13\n"
    "  movdqu 240(%rcx), %xmm14\n"
    "  movdqu 256(%rcx), %xmm15\n"
    "  movl $1, %eax\n"
    "  jmp *%rdx\n");
#elif defined(__x86_64__) && !defined(_WIN32)
// System V AMD64：第一个参数在 %rdi。语义与 Win64 版逐条对应：
// 保存调用方返回点/栈/callee-saved 到 landing，landing 入栈，返回 0；
// qot_ljmp（setjmp/longjmp 的 longjmp 侧）恢复后本函数以 RAX=1 返回。
// 该 thunk 自身无栈帧且保留全部 callee-saved，调用方无需 returns_twice。
__asm__(
    ".globl qotmir_try_enter\n"
    ".type qotmir_try_enter, @function\n"
    "qotmir_try_enter:\n"
    "  movq qotrt_landings(%rip), %rax\n"
    "  movq %rax, 64(%rdi)\n"
    "  movq %rdi, qotrt_landings(%rip)\n"
    "  movq (%rsp), %rax\n"
    "  movq %rax, 0(%rdi)\n"
    "  leaq 8(%rsp), %rax\n"
    "  movq %rax, 8(%rdi)\n"
    "  movq %rbp, 16(%rdi)\n"
    "  movq %rbx, 24(%rdi)\n"
    "  movq %r12, 32(%rdi)\n"
    "  movq %r13, 40(%rdi)\n"
    "  movq %r14, 48(%rdi)\n"
    "  movq %r15, 56(%rdi)\n"
    "  xorl %eax, %eax\n"
    "  ret\n"
    ".size qotmir_try_enter, .-qotmir_try_enter\n");
#endif
void qotmir_try_leave(QotMirLanding* landing) {
    QotMirLandingImpl* l = reinterpret_cast<QotMirLandingImpl*>(landing);
    qotrt_landings = l->prev;
}
void qotmir_depth_enter(void) {
    ++qotmir_mir_depth;
    if (qotmir_mir_depth > qotrt_max_depth) qotrt_fail_depth(qotmir_mir_depth);
}
void qotmir_depth_leave(void) {
    if (qotmir_mir_depth > 0) --qotmir_mir_depth;
}
void qotmir_landing_prepare(void* landing) {
    if (!landing) return;
    char* p = static_cast<char*>(landing);
    int cb = qotrt_cb_depth;
    int dep = qotmir_mir_depth;
    uint64_t mark = static_cast<uint64_t>(g_unwind_refs.size());
    std::memcpy(p + 72, &cb, sizeof(cb));
    std::memcpy(p + 80, &dep, sizeof(dep));
    std::memcpy(p + 88, &mark, sizeof(mark));
}
void qotmir_landing_after_enter(void* landing, int hit) {
    if (!hit || !landing) return;
    char* p = static_cast<char*>(landing);
    int savedCb = 0, savedDepth = 0;
    uint64_t mark = 0;
    std::memcpy(&savedCb, p + 72, sizeof(savedCb));
    std::memcpy(&savedDepth, p + 80, sizeof(savedDepth));
    std::memcpy(&mark, p + 88, sizeof(mark));
    qotrt_cb_depth = savedCb;
    qotmir_mir_depth = savedDepth;
    unwind_restore_to(static_cast<size_t>(mark));
}
void qotmir_throw(const void* v16) {
    // MIR ownership：Throw 位置的 Owned 引用直接移交异常通道（不再额外 Retain）。
    V16 x = *asv(v16);
    qotrt_throw(x);
}
void qotmir_rethrow(void) { qotrt_throw(qotrt_thrown); }
void qotmir_thrown_get(void* out_v16) {
    V16* o = asv(out_v16);
    *o = qotrt_thrown;
    qotmir_retain(o);  // Thrown rvalue 产出新的 Owned 引用（catch 局部稍后释放）
}

// ---- Round 5：对象模型/闭包/显式 Env 运行时支持 ----
void qotmir_register_class(int32_t tid, const char* name, int32_t nfields,
                           int32_t nfids, const int32_t* foff,
                           int32_t nmids, const int32_t* mfns) {
    if (tid < 0) return;
    if (static_cast<size_t>(tid) >= g_classes.size()) g_classes.resize(static_cast<size_t>(tid) + 1);
    ClassMeta& cm = g_classes[static_cast<size_t>(tid)];
    cm.name = name ? name : "";
    cm.nfields = nfields;
    cm.foff.assign(static_cast<size_t>(nfids > 0 ? nfids : 0), -1);
    for (int32_t i = 0; foff && i < nfids; ++i) cm.foff[static_cast<size_t>(i)] = foff[i];
    cm.mfns.assign(static_cast<size_t>(nmids > 0 ? nmids : 0), -1);
    for (int32_t i = 0; mfns && i < nmids; ++i) cm.mfns[static_cast<size_t>(i)] = mfns[i];
    if (tid < 1024) {  // qotc.exe/Linux 运行时表上限；生成程序按类型数发射足量零行
        qotrt_types[tid].name = cm.name.c_str();
        qotrt_types[tid].nfields = nfields;
        qotrt_types[tid].foff = cm.foff.empty() ? nullptr : cm.foff.data();
        qotrt_types[tid].mfns = nullptr;
        if (qotrt_ntypes <= tid) qotrt_ntypes = tid + 1;
    }
}

void qotmir_set_invoke_hook(QotMirInvokeHook hook, void* ctx) {
    g_hook = hook;
    g_hook_ctx = ctx;
}

void qotmir_root_env_create(void* outV16, int32_t nslots) {
    if (g_have_root_env) qotmir_root_env_clear();
    const int32_t n = nslots > 0 ? nslots : 0;
    V16 env;
    qotmir_heap_env(&env, n, nullptr);
    if (env.u.p) {
        QotMirEnv* e = static_cast<QotMirEnv*>(env.u.p);
        for (int32_t i = 0; i < n; ++i) {
            e->a[i].t = VT_NULL;
            e->a[i].u.p = nullptr;
        }
    }
    g_root_env = env;
    qotmir_retain(&g_root_env);  // 运行时全局持有一份
    g_have_root_env = true;
    if (outV16) *asv(outV16) = env;  // 调用方拿到一份自有引用（交给 main）
}

void qotmir_root_env_retain(void* outV16) {
    V16* out = asv(outV16);
    if (!g_have_root_env) {
        set_null(out);
        return;
    }
    *out = g_root_env;
    qotmir_retain(out);
}

void qotmir_root_env_clear(void) {
    if (!g_have_root_env) return;
    qotmir_release(&g_root_env);
    g_root_env.t = VT_NONE;
    g_root_env.u.p = nullptr;
    g_have_root_env = false;
}

void qotmir_arg_copy_retain(void* outV16, const void* argsV16, int32_t argc,
                            int32_t idx, int32_t missingKind) {
    V16* o = asv(outV16);
    if (idx >= 0 && idx < argc && argsV16) {
        const V16* a = static_cast<const V16*>(argsV16);
        *o = owned_copy(a[idx]);
        return;
    }
    if (missingKind == 1) set_null(o);
    else set_none(o);
}

void qotmir_pack_rest(void* outV16, const void* argsV16, int32_t start,
                      int32_t argc) {
    V16* o = asv(outV16);
    int32_t cnt = argc - start;
    if (cnt < 0) cnt = 0;
    V16 arr;
    qotmir_heap_arr(&arr, cnt);
    if (argsV16) {
        const V16* a = static_cast<const V16*>(argsV16);
        for (int32_t j = 0; j < cnt; ++j) {
            V16 elem = owned_copy(a[start + j]);
            qotmir_heap_arr_set(&arr, j, &elem);
        }
    }
    *o = arr;
}

void qotmir_env_from_raw_retain(void* outV16, void* rawEnv) {
    V16* o = asv(outV16);
    if (!rawEnv) {
        set_null(o);
        return;
    }
    o->t = VT_ENV;
    o->u.p = rawEnv;
    qotmir_retain(o);
}

}  // extern "C"
