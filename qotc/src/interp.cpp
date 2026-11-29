// S4 · C++ 直译器：语义全部委托 qotrt_*，这里只有取指-派发。
#include "qotc/interp.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// 生成 C 里由 cgen 逐 TU 定义的 runtime 全局（头内是全局 extern 声明）；
// 直译器自己定义一份（S4）——必须在 namespace qotc 之外。
constexpr int kS4MaxClo = 256;
QotCloFn qot_clo_fns[kS4MaxClo] = {};
QotCloFn qot_method_fns[kS4MaxClo] = {};
int qotrt_clo_count = 0;
QTypeDesc qotrt_types[kS4MaxClo] = {};
int qotrt_ntypes = 0;

namespace qotc {
namespace {

struct InterpError : std::runtime_error {
    explicit InterpError(const std::string &m) : std::runtime_error(m) {}
};

struct QotThrow {
    V16 value;
};

struct Frame {
    const LirFunction *f = nullptr;
    QEnv *env = nullptr;
    std::vector<V16> v;
    std::vector<double> d;
    std::vector<int> handlers;
    int pc = 0;
    V16 ret = qotrt_none_v();
};

class Interp;

Interp *g_interp = nullptr;
std::vector<std::string> g_cloNames(kS4MaxClo);
// 方法 thunk 槽 → 函数名。注意 mid 按**方法名**全局编号（value 在 Point/
// Counter/Summer 里同 mid），必须按 (类, mid) 分配独立 thunk 槽。
std::vector<std::string> g_methodNames(kS4MaxClo);
V16 g_thrown = qotrt_none_v();

// 闭包/方法入口 thunk：C++ 模板展开出静态函数指针，语义仍回到解释器本身。
template<int N>
void cloThunk(V16 *ret, V16 *args, int argc, int depth, QEnv *env) {
    g_interp->callThunk(N, ret, args, argc, depth, env);
}
template<int N>
void methThunk(V16 *ret, V16 *args, int argc, int depth, QEnv *env) {
    g_interp->callMethodThunk(N, ret, args, argc, depth, env);
}

template<std::size_t... Ns>
void registerThunksImpl(std::index_sequence<Ns...>) {
    ((qot_clo_fns[(int)Ns] = &cloThunk<(int)Ns>), ...);
    ((qot_method_fns[(int)Ns] = &methThunk<(int)Ns>), ...);
}
void registerThunks() {
    registerThunksImpl(std::make_index_sequence<kS4MaxClo>{});
    // runtime 的闭包调用守卫按 qotrt_clo_count 界定表长（runtime.h:2748）
    qotrt_clo_count = kS4MaxClo;
}

class Interp {
public:
    explicit Interp(const LirProgram &p) : p_(p) {}

    int run(int argc, char **argv) {
        // AOT exe 的 main 恒有 argc>=1（argv[0]=exe 路径），args_get() 排除
        // argv[0] 后为空；直译器也要给同形态，否则 args_get() 非空。
        static char kArgv0[] = "qotc_run";
        char *fakeArgv[2] = {kArgv0, nullptr};
        if (argc <= 0 || argv == nullptr) {
            argc = 1;
            argv = fakeArgv;
        }
        qotrt_init_args(argc, argv);
        qotrt_init_limits();
        prepareTypeTables();
        prepareGlobals();
        g_interp = this;
        call(&p_.main, {}, 0, nullptr);
        return 0;
    }

    // thunk 回调（闭包/对象方法）
    void callThunk(int idx, V16 *ret, V16 *args, int argc, int depth, QEnv *env) {
        if (idx < 0 || idx >= (int)g_cloNames.size() || g_cloNames[(size_t)idx].empty())
            throw InterpError("closure thunk: bad index");
        const LirFunction *f = p_.findFunc(g_cloNames[(size_t)idx]);
        if (f == nullptr) throw InterpError("closure thunk: missing function");
        *ret = call(f, std::vector<V16>(args, args + argc), depth, env);
    }
    void callMethodThunk(int idx, V16 *ret, V16 *args, int argc, int depth, QEnv *env) {
        if (idx < 0 || idx >= (int)g_methodNames.size() ||
            g_methodNames[(size_t)idx].empty())
            throw InterpError("method thunk: bad index");
        const LirFunction *f = p_.findFunc(g_methodNames[(size_t)idx]);
        if (f == nullptr) throw InterpError("method thunk: missing function");
        *ret = call(f, std::vector<V16>(args, args + argc), depth, env);
    }

private:
    const LirProgram &p_;
    std::vector<V16> globals_;
    std::vector<int32_t> foffFlat_;
    std::vector<std::vector<QotCloFn>> mfns_;
    std::vector<QTypeDesc> types_;

    // S4 的类型表与 cgen_out.cpp 同形：foff[全局 fid] → 偏移；
    // mfns[全局 mid] → thunk（thunk 再回到本解释器）。
    void prepareTypeTables() {
        const auto &meta = p_.objmeta;
        const int nf = std::max(1, meta.nfields);
        const int nm = std::max(1, meta.nmethods);
        g_methodNames.assign(kS4MaxClo, std::string());
        int methodThunkIdx = 0;
        types_.clear();
        mfns_.clear();
        // 先 reserve：下面把 foff/mfns 的裸指针写进 QTypeDesc，vector 扩容
        // 会让先前类的指针失效（gs1/gs3 的字段读成 0 就是这么来的）。
        foffFlat_.clear();
        foffFlat_.reserve(meta.classes.size() * (size_t)nf);
        mfns_.reserve(meta.classes.size());
        types_.reserve(meta.classes.size() + 1);
        for (size_t k = 0; k < meta.classes.size(); k++) {
            const auto &cls = meta.classes[k];
            std::vector<int32_t> foff((size_t)nf, -1);
            for (int off = 0; off < (int)cls.fields.size(); off++) {
                auto it = meta.fieldIds.find(cls.fields[(size_t)off]);
                if (it != meta.fieldIds.end() && it->second >= 0 && it->second < nf)
                    foff[(size_t)it->second] = off;
            }
            foffFlat_.insert(foffFlat_.end(), foff.begin(), foff.end());
            std::vector<QotCloFn> mfns((size_t)nm, nullptr);
            for (const auto &mv : cls.methods) {
                auto it = meta.methodIds.find(mv.first);
                if (it != meta.methodIds.end() && it->second >= 0 && it->second < nm &&
                    methodThunkIdx < kS4MaxClo) {
                    const int mid = it->second;
                    const int slot = methodThunkIdx++;
                    g_methodNames[(size_t)slot] = mv.second;
                    mfns[(size_t)mid] = qot_method_fns[slot];
                }
            }
            mfns_.push_back(std::move(mfns));
            types_.push_back(QTypeDesc{cls.name.c_str(), (int)cls.fields.size(),
                                       foffFlat_.data() + (k * (size_t)nf),
                                       mfns_.back().data()});
        }
        if (types_.empty()) types_.push_back(QTypeDesc{"", 0, nullptr, nullptr});
        for (size_t k = 0; k < types_.size() && k < kS4MaxClo; k++)
            qotrt_types[k] = types_[k];
        qotrt_ntypes = (int)types_.size();
    }

    static bool isGlobal(int32_t s) { return (s & (int32_t)LIR_GLOBAL_BIT) != 0; }
    static bool isUpval(int32_t s) { return (s & (int32_t)LIR_UPVAL_BIT) != 0; }

    // 全局槽**一次性预铺**（与 prepareTypeTables 的 reserve 同款纪律）。
    // slot() 对 global 槽是「按需 resize」，而运行期任何一次 resize 都可能
    // 让先前取到的 V16& 引用悬垂 —— `slot(dst) = cslot(src)` 这种复制会读到
    // 已释放内存。g++ -O2（Linux）上实测直接读到 tag=16 的野值，表现为
    // 「数组 for-in 首循环零次」（t13_foreach），MinGW（Windows）侥幸存活。
    void prepareGlobals() {
        size_t mx = 0;
        bool any = false;
        auto note = [&](int32_t s) {
            if (s < 0) return; // -1 = 空操作数哨兵（CONST_VAL 的 const[-1] 也用）
            if (!isGlobal(s)) return;
            const size_t k = (size_t)plain(s);
            if (!any || k > mx) {
                mx = k;
                any = true;
            }
        };
        auto scan = [&](const LirFunction &f) {
            for (const auto &ins : f.instrs) {
                note(ins.dst);
                note(ins.a);
                note(ins.b);
                note(ins.c);
                for (int32_t s : ins.args) note(s);
            }
            for (const auto &g : f.entry_guards) note(g.first);
            for (const auto &kv : f.slot_forms) note(kv.first);
        };
        scan(p_.main);
        for (const auto &kv : p_.funcs) scan(kv.second);
        if (any) globals_.assign(mx + 1, qotrt_none_v());
    }
    static int32_t plain(int32_t s) {
        return s & ~((int32_t)LIR_GLOBAL_BIT | (int32_t)LIR_UPVAL_BIT);
    }

    V16 &slot(int32_t s, Frame &fr) {
        if (isGlobal(s)) {
            const int32_t k = plain(s);
            if (k < 0 || k > 1000000) throw InterpError("bad global slot");
            // 运行期禁止扩容：resize 会让此前取到的 V16& 悬垂（= 静默 UB）。
            // prepareGlobals() 已按 LIR 元数据铺满，越界即是预扫漏项 —— 报错
            // 比读到野值强。
            if ((size_t)k >= globals_.size())
                throw InterpError("bad global slot（未预分配，检查 prepareGlobals 扫描面）");
            return globals_[(size_t)k];
        }
        if (isUpval(s)) {
            // 编码同 lir_cgen._upval_levels/_upval_idx：bit20-28 = 词法层，
            // 低 20 位 = 该层 env 的下标（此前误把整个位置当索引 → 1048576）。
            const int level = (s >> 20) & 0x1FF;
            const int32_t k = s & 0xFFFFF;
            QEnv *e = fr.env;
            for (int l = 0; l < level && e != nullptr; l++) e = e->parent;
            if (e == nullptr || k < 0 || k >= e->n) {
                char msg[96];
                std::snprintf(msg, sizeof(msg),
                              "bad upval slot L%d/%d (env=%p n=%d)", level, (int)k,
                              (void *)e, e ? e->n : -1);
                throw InterpError(msg);
            }
            return e->a[k];
        }
        if (s < 0 || s >= (int32_t)fr.v.size()) throw InterpError("bad local slot");
        return fr.v[(size_t)s];
    }
    const V16 &cslot(int32_t s, const Frame &fr) {
        return const_cast<Interp *>(this)->slot(s, const_cast<Frame &>(fr));
    }

    static std::string ntName(const LirFunction &f, int idx) {
        if (idx < 0 || idx >= (int)f.name_table.size()) return std::string();
        return f.name_table[(size_t)idx];
    }

    V16 constVal(const LirConstVal &cv) {
        switch (cv.kind) {
            case LirConstVal::Kind::Bool: return qotrt_bool(cv.b);
            case LirConstVal::Kind::Int: {
                if (!cv.big) return qotrt_int(cv.i);
                char *end = nullptr;
                long long v = std::strtoll(cv.bigText.c_str(), &end, 10);
                if (end && *end == '\0') return qotrt_int(v);
                return qotrt_num(std::strtod(cv.bigText.c_str(), nullptr));
            }
            case LirConstVal::Kind::Float: return qotrt_num(cv.f);
            case LirConstVal::Kind::Str:
            case LirConstVal::Kind::Bytes:
                return qotrt_str(cv.s.c_str(), (int)cv.s.size());
            // 常量池 None = QOT 的 null 字面量（VT_NULL），不是内部 VT_NONE。
            case LirConstVal::Kind::None:
            default: return qotrt_null_v();
        }
    }

    int closureIdx(const std::string &nm) {
        for (int k = 0; k < kS4MaxClo; k++)
            if (g_cloNames[(size_t)k] == nm) return k;
        for (int k = 0; k < kS4MaxClo; k++)
            if (g_cloNames[(size_t)k].empty()) {
                g_cloNames[(size_t)k] = nm;
                return k;
            }
        throw InterpError("closure table full");
    }

    V16 call(const LirFunction *f, const std::vector<V16> &args, int depth, QEnv *env) {
        if (f == nullptr) throw InterpError("call: null function");
        if (depth > 500) throw InterpError("call depth exceeded");
        Frame fr;
        fr.f = f;
        fr.env = env;
        fr.v.resize((size_t)(f->n_slots_v > f->n_bind_slots ? f->n_slots_v
                                                          : f->n_bind_slots),
                    qotrt_none_v());
        fr.d.assign((size_t)f->n_slots_f, 0.0);
        for (size_t k = 0; k < args.size() && k < (size_t)f->n_bind_slots; k++)
            fr.v[k] = args[k];

        const auto &ins = f->instrs;
        while (fr.pc >= 0 && fr.pc < (int)ins.size()) {
            const LirInstr &i = ins[(size_t)fr.pc++];
            try {
                switch (i.op) {
                case LIR_NOP:
                case LIR_GUARD_NUM:
                case LIR_GUARD_TYPE:
                case LIR_ARENA_PUSH:
                case LIR_ARENA_RESET:
                    break;
                case LIR_TRY_PUSH:
                    fr.handlers.push_back(i.target);
                    break;
                case LIR_TRY_POP:
                    if (!fr.handlers.empty()) fr.handlers.pop_back();
                    break;
                case LIR_THROW:
                    g_thrown = cslot(i.a, fr);
                    throw QotThrow{g_thrown};
                case LIR_THROWVAL:
                    slot(i.dst, fr) = g_thrown;
                    break;
                case LIR_CONST_F64:
                    fr.d[(size_t)i.dst] = i.imm;
                    break;
                case LIR_CONST_VAL: {
                    const LirConstVal *cv = (i.a >= 0 && i.a < (int)p_.const_pool.size())
                                                ? &p_.const_pool[(size_t)i.a]
                                                : nullptr;
                    // const[-1] = null 字面量（不是内部 VT_NONE）
                    slot(i.dst, fr) = cv ? constVal(*cv) : qotrt_null_v();
                    break;
                }
                case LIR_MOV_V: {
                    const V16 src = cslot(i.a, fr);
                    slot(i.dst, fr) = src;
#ifdef QOT_S4_TRACE
                    if (std::getenv("QOT_S4_TRACE"))
                        std::fprintf(stderr, "[s4] MOV dst=%d src=%d t=%d p=%p\n",
                                     (int)i.dst, (int)i.a, (int)src.t, src.u.p);
#endif
                    break;
                }
                case LIR_MOV_F:
                    fr.d[(size_t)i.dst] = fr.d[(size_t)i.a];
                    break;
                case LIR_ARITH_GEN: {
                    V16 a = cslot(i.a, fr), b = cslot(i.b, fr), out;
                    qotrt_arith(i.pred, &a, &b, &out);
#ifdef QOT_S4_TRACE
                    if (std::getenv("QOT_S4_TRACE"))
                        std::fprintf(stderr, "[s4] ARITH op=%d a(t=%d i=%lld d=%g) b(t=%d i=%lld d=%g) -> t=%d i=%lld d=%g\n",
                                     (int)i.pred, (int)a.t, (long long)a.u.i, a.u.d,
                                     (int)b.t, (long long)b.u.i, b.u.d,
                                     (int)out.t, (long long)out.u.i, out.u.d);
#endif
                    slot(i.dst, fr) = out;
                    break;
                }
                case LIR_UNARY_GEN: {
                    V16 a = cslot(i.a, fr), out;
                    qotrt_unary(i.pred, &a, &out);
                    slot(i.dst, fr) = out;
                    break;
                }
                case LIR_ADD_F: case LIR_SUB_F: case LIR_MUL_F:
                case LIR_DIV_F: case LIR_MOD_F: case LIR_POW_F: {
                    const double a = fr.d[(size_t)i.a], b = fr.d[(size_t)i.b];
                    double r = 0.0;
                    if (i.op == LIR_ADD_F) r = a + b;
                    else if (i.op == LIR_SUB_F) r = a - b;
                    else if (i.op == LIR_MUL_F) r = a * b;
                    else if (i.op == LIR_DIV_F) r = qotrt_fdiv(a, b);
                    else if (i.op == LIR_MOD_F) r = qotrt_fmod_(a, b);
                    else r = std::pow(a, b);
                    fr.d[(size_t)i.dst] = r;
                    break;
                }
                case LIR_CMP_F: {
                    const double a = fr.d[(size_t)i.a], b = fr.d[(size_t)i.b];
                    bool r = false;
                    switch (i.pred) {
                        case 7: r = a > b; break;
                        case 8: r = a < b; break;
                        case 9: r = a >= b; break;
                        case 10: r = a <= b; break;
                        case 11: r = a == b; break;
                        default: r = a != b; break;
                    }
                    slot(i.dst, fr) = qotrt_bool(r);
                    break;
                }
                case LIR_NEG_F:
                    fr.d[(size_t)i.dst] = -fr.d[(size_t)i.a];
                    break;
                case LIR_LOAD_F64: {
                    const V16 &s = cslot(i.a, fr);
                    fr.d[(size_t)i.dst] = (s.t == VT_NUM) ? s.u.d : 0.0;
                    break;
                }
                case LIR_STORE_F64:
                    slot(i.dst, fr) = qotrt_num(fr.d[(size_t)i.a]);
                    break;
                case LIR_JMP:
                    fr.pc = i.target;
                    break;
                case LIR_BR_IF_NOT:
                case LIR_BR_IF: {
                    V16 a = cslot(i.a, fr);
                    const bool t = qotrt_truthy_str(&a) != nullptr;
#ifdef QOT_S4_TRACE
                    if (std::getenv("QOT_S4_TRACE"))
                        std::fprintf(stderr, "[s4] BR%s slot=%d t=%d i=%lld d=%g truthy=%d -> %d\n",
                                     (i.op == LIR_BR_IF) ? "IF" : "IF_NOT", (int)i.a,
                                     (int)a.t, (long long)a.u.i, a.u.d, (int)t,
                                     (t == (i.op == LIR_BR_IF)) ? i.target : -1);
#endif
                    if (t == (i.op == LIR_BR_IF)) fr.pc = i.target;
                    break;
                }
                case LIR_BR_F: {
                    const bool t = fr.d[(size_t)i.a] != 0.0;
                    if (t == (i.pred == 0)) fr.pc = i.target;
                    break;
                }
                case LIR_CALL_USER: {
                    const std::string nm = ntName(*f, i.func_idx);
                    const LirFunction *callee = p_.findFunc(nm);
                    if (callee == nullptr && nm == f->name) callee = f;
                    std::vector<V16> as;
                    as.reserve(i.args.size());
                    for (int32_t s : i.args) as.push_back(cslot(s, fr));
                    slot(i.dst, fr) = call(callee, as, depth + 1, fr.env);
                    break;
                }
                case LIR_CALL_BUILTIN: {
                    const std::string nm = ntName(*f, i.name_idx);
                    BuiltinFn fn = findBuiltin(nm);
                    if (fn == nullptr)
                        throw InterpError("interp: unsupported builtin " + nm);
                    V16 as[64];
                    const int n = (int)i.args.size() > 64 ? 64 : (int)i.args.size();
                    for (int k = 0; k < n; k++) as[k] = cslot(i.args[(size_t)k], fr);
                    slot(i.dst, fr) = fn(as, n);
#ifdef QOT_S4_TRACE
                    if (std::getenv("QOT_S4_TRACE")) {
                        const V16 r = slot(i.dst, fr);
                        std::fprintf(stderr, "[s4] CALL %s argc=%d tag0=%d -> t=%d i=%lld d=%g p=%p\n",
                                     nm.c_str(), n, n > 0 ? (int)as[0].t : -1,
                                     (int)r.t, (long long)r.u.i, r.u.d, r.u.p);
                    }
#endif
                    break;
                }
                case LIR_ENV_NEW: {
                    QEnv *parent = fr.env;
                    fr.env = (i.a == 0) ? qotrt_env_link0(parent)
                                        : qotrt_env_new(i.a, parent);
                    slot(i.dst, fr) = qotrt_env_v(fr.env);
                    break;
                }
                case LIR_MAKE_CLOSURE: {
                    const std::string nm = ntName(*f, i.func_idx);
                    const int idx = closureIdx(nm);
                    QEnv *env = (i.a >= 0) ? qotrt_env_of(cslot(i.a, fr)) : fr.env;
                    slot(i.dst, fr) = qotrt_closure_new(idx, env);
                    break;
                }
                case LIR_CALL_DYNAMIC: {
                    V16 callee = cslot(i.a, fr);
                    V16 as[64];
                    const int n = (int)i.args.size() > 64 ? 64 : (int)i.args.size();
                    for (int k = 0; k < n; k++) as[k] = cslot(i.args[(size_t)k], fr);
                    if (callee.t != VT_CLOSURE)
                        throw InterpError("interp: call on non-closure");
                    QClosure *cl = (QClosure *)callee.u.p;
                    if (cl->fn < 0 || cl->fn >= kS4MaxClo)
                        throw InterpError("interp: bad closure index");
                    V16 out;
                    qot_clo_fns[cl->fn](&out, as, n, depth + 1, cl->env);
                    slot(i.dst, fr) = out;
                    break;
                }
                case LIR_FIELD_GET: {
                    V16 o = cslot(i.a, fr);
                    V16 out = qotrt_null_v();
                    if (o.t == VT_OBJ) {
                        QObj *ob = (QObj *)o.u.p;
                        const QTypeDesc &td = qotrt_types[ob->tid];
                        const int32_t off = (i.pred >= 0 && i.pred < p_.objmeta.nfields)
                                                ? td.foff[i.pred] : -1;
                        if (off >= 0) out = ob->a[off];
                    }
                    slot(i.dst, fr) = out;
                    break;
                }
                case LIR_FIELD_SET: {
                    V16 o = cslot(i.a, fr);
                    if (o.t == VT_OBJ) {
                        QObj *ob = (QObj *)o.u.p;
                        const int32_t off = (i.pred >= 0 && i.pred < p_.objmeta.nfields)
                                                ? qotrt_types[ob->tid].foff[i.pred] : -1;
                        if (off >= 0) {
                            V16 v = cslot(i.c, fr);
                            if (v.t == VT_NONE) v = qotrt_null_v();
                            ob->a[off] = v;
                        }
                    }
                    break;
                }
                case LIR_CALL_OMETHOD: {
                    V16 as[64];
                    const int n = (int)i.args.size() > 64 ? 64 : (int)i.args.size();
                    for (int k = 0; k < n; k++) as[k] = cslot(i.args[(size_t)k], fr);
                    V16 out = qotrt_null_v();
                    if (n > 0 && as[0].t == VT_OBJ) {
                        QObj *ob = (QObj *)as[0].u.p;
                        QotCloFn m = (i.pred >= 0 && i.pred < p_.objmeta.nmethods)
                                         ? qotrt_types[ob->tid].mfns[i.pred]
                                         : nullptr;
                        if (m != nullptr) m(&out, as, n, depth + 1, nullptr);
                    } else {
                        const std::string nm = ntName(*f, i.name_idx);
                        BuiltinFn fn = findBuiltin(nm);
                        if (fn != nullptr) out = fn(as, n);
                        else {
                            const LirFunction *c = p_.findFunc(nm);
                            if (c != nullptr)
                                out = call(c, std::vector<V16>(as, as + n), depth + 1,
                                           fr.env);
                        }
                    }
                    slot(i.dst, fr) = out;
                    break;
                }
                case LIR_INDEX_GET: {
                    V16 c = cslot(i.a, fr), idx = cslot(i.b, fr), out;
                    qotrt_index_get(&c, &idx, &out);
                    slot(i.dst, fr) = out;
                    break;
                }
                case LIR_INDEX_SET: {
                    V16 c = cslot(i.a, fr), idx = cslot(i.b, fr), val = cslot(i.c, fr);
                    qotrt_index_set(&c, &idx, &val);
                    break;
                }
                case LIR_MAKE_ARRAY: {
                    V16 out = qotrt_arr_new(i.argc > 4 ? i.argc : 4);
                    for (int32_t s : i.args) {
                        V16 v = cslot(s, fr);
                        qotrt_arr_push((QArr *)out.u.p, v);
                    }
                    slot(i.dst, fr) = out;
#ifdef QOT_S4_TRACE
                    if (std::getenv("QOT_S4_TRACE"))
                        std::fprintf(stderr, "[s4] ARRNEW dst=%d t=%d p=%p len=%d\n",
                                     (int)i.dst, (int)out.t, out.u.p,
                                     (int)((QArr *)out.u.p)->len);
#endif
                    break;
                }
                case LIR_MAKE_DICT: {
                    V16 out = qotrt_dict_new();
                    for (int k = 0; k < i.argc; k++) {
                        V16 key = cslot(i.args[(size_t)(2 * k)], fr);
                        V16 val = cslot(i.args[(size_t)(2 * k + 1)], fr);
                        if (key.t == VT_STR) {
                            QStr *kk = (QStr *)key.u.p;
                            *qotrt_dict_at((QDict *)out.u.p, kk->s, kk->len,
                                           qotrt_vhash(&key)) = val;
                        }
                    }
                    slot(i.dst, fr) = out;
                    break;
                }
                case LIR_RET_V: {
                    V16 r = cslot(i.a, fr);
                    // QOT 源层没有"内部 NONE"这个值；未赋值槽回传按 null 口径
                    // （AOT 的函数出口统一 qotrt_null_v()）。
                    if (r.t == VT_NONE) r = qotrt_null_v();
                    return r;
                }
                case LIR_RET_F:
                    return qotrt_num(fr.d[(size_t)i.a]);
                case LIR_STOP:
                    return qotrt_none_v();
                default:
                    throw InterpError("interp: unsupported LIR op " +
                                      std::string(lirOpName(i.op)));
                }
            } catch (const QotThrow &t) {
                if (fr.handlers.empty()) throw;
                g_thrown = t.value;
                fr.pc = fr.handlers.back();
                fr.handlers.pop_back();
            }
        }
        return fr.ret;
    }
};

}  // namespace

BuiltinFn findBuiltin(const std::string &name) {
    for (int k = 0; k < kBuiltinDispatchCount; k++)
        if (name == kBuiltinDispatch[k].name) return kBuiltinDispatch[k].fn;
    return nullptr;
}

V16 s4ArgsGet() { return qotrt_arr_new(4); }

int runInterp(const LirProgram &prog, int argc, char **argv) {
    try {
        registerThunks();
        g_cloNames.assign(kS4MaxClo, std::string());
        Interp it(prog);
        return it.run(argc, argv);
    } catch (QotThrow &t) {
        // F2 契约：未捕获 throw = 确定性致命（stderr [2001] + exit 124）
        (void)t;
        std::fprintf(stderr, "\033[31m[错误] [2001]\033[0m\n"
                             "\033[1m未捕获的异常\033[0m\n");
        return 124;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[interp] %s\n", e.what());
        return 1;
    }
}

}  // namespace qotc
