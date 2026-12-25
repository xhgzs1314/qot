#include "qotc/interp.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <future>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#if defined(_WIN32)
#include <process.h>
#else
#include <pthread.h>
#endif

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

#if defined(__GNUC__) || defined(__clang__)
#define S4_INLINE inline __attribute__((always_inline))
#define S4_LIKELY(x) __builtin_expect(!!(x), 1)
#define S4_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#define S4_INLINE inline
#define S4_LIKELY(x) (!!(x))
#define S4_UNLIKELY(x) (!!(x))
#endif

// 内建名 → 函数指针。只在加载期调用（每个调用点一次），运行期热路径不再
// 扫这 540 项的表（P0-1）。保留纯线性扫描：调用点数量级远小于表长。
BuiltinFn builtinLookup(std::string_view name) {
    for (int k = 0; k < kBuiltinDispatchCount; k++)
        if (name == kBuiltinDispatch[k].name) return kBuiltinDispatch[k].fn;
    return nullptr;
}

struct InterpError : std::runtime_error {
    explicit InterpError(const std::string &m,
                         int code = QOT_ERR_SYSTEM,
                         int exitCode = QOT_EXIT_RUNTIME)
        : std::runtime_error(m), code(code), exitCode(exitCode) {}
    int code;
    int exitCode;
};

// 递归深度超限：与 AOT qotrt_fail_depth 同一诊断、同一退出码。
struct DepthError : std::runtime_error {
    DepthError(int d, int lim) : std::runtime_error("call depth exceeded"),
                                 depth(d), limit(lim) {}
    int depth;
    int limit;
};

struct QotThrow {
    V16 value;
};

// 帧执行结果：Ok = 正常返回（值走 out 形参）；Throw = 正在展开，抛出值在
// g_thrown。用返回值而不是 C++ 异常传播，是「跨帧异常 O(D) → O(1)」的核心
// （详见 runFrame 的注释）。C++ 异常只在原语回调边界与顶层诊断保留。
enum class RunStat : uint8_t { Ok = 0, Throw = 1 };

struct FuncCode;

// ---------------------------------------------------------------- 扁平指令
//
// 一条 Op = 一条 LIR 指令在「加载期就算清楚」的形态：字段全部 POD，72 字节
// （一条 cache line 内）。原来的 LirInstr 是 ~104 字节且带
// std::vector<int32_t> args / std::shared_ptr srcOp 两处间接。
//
// 字段用途按 op 区分（未用到的恒为构造默认值）：
//   dst/a/b/c   槽号（编码同 lir.h：bit30=GLOBAL，bit29=UPVAL，低 29 位槽号）
//   pred        语义子码（ARITH/UNARY/CMP 的 op，BR_F 的方向）/ 字段 id /
//               方法 id / MAKE_CLOSURE 的闭包表槽（加载期预分配）
//   target      跳转目标 pc（已被压缩重定向）
//   argc        语义参数个数（MAKE_DICT = 键值对个数）
//   nargs       实参槽个数（args 数组长度）
//   imm         CONST_F64 的立即数
//   args        池化实参槽表（加载期一次性建好，运行期只读）
//   callee      CALL_USER / CALL_OMETHOD 回退的预解析目标
//   builtin     CALL_BUILTIN / CALL_OMETHOD 的预解析函数指针
struct Op {
    uint8_t op = LIR_NOP;
    int32_t dst = -1;
    int32_t a = -1;
    int32_t b = -1;
    int32_t c = -1;
    int32_t pred = 0;
    int32_t target = 0;
    int32_t argc = 0;
    int32_t nargs = 0;
    double imm = 0.0;
    const int32_t *args = nullptr;
    const FuncCode *callee = nullptr;
    BuiltinFn builtin = nullptr;
    // 【可鉴符】typed 域错误判定（报告 §4 问题 C）：
    //   ARITH_GEN   → NativeType 数值（1=i32 2=u32 3=i64 4=u64）
    //   CALL_BUILTIN→ 1（int_div / int_mod 的除零判定）
    // 0 = 不判定（动态域语义原样）。与 AOT 裸档/`--safe` 同契约。
    uint8_t natcheck = 0;
};

// 融合指令：直译器私有号段，紧接 LIR 冻结号段（0..45）之后。
// 它们**只存在于 Op 数组里**，不进 LIR、不落任何产物 —— 所以 `--emit=*`
// 与 AOT 后端的代码生成一个字节都不会变（融合是「只为解释器再变形一次」）。
//
//   OP_CMP_BR   = ARITH_GEN(比较) + BR_IF[_NOT]                     （3 条 → 1 条）
//   OP_CMP_BR2  = ARITH_GEN(比较) + BR_IF[_NOT] + JMP               （3 条 → 1 条，双目标）
//   OP_FOR_LOOP = ARITH(i ±= k) + JMP head + OP_CMP_BR2(用 i 比较)  （3 条 → 1 条）
//
// 字段复用（融合指令自带语义，不与 LIR 字段冲突）：
//   CMP_BR / CMP_BR2 : a,b = 比较操作数；pred = 比较子码；target = 成立侧；
//                      c = 不成立侧（仅 CMP_BR2）；argc = 1 表示 BR_IF（成立才跳）
//   FOR_LOOP         : dst = 归纳变量；a = 比较的另一侧；b = 步长常量槽；
//                      pred = 比较子码；target/c = 成立/不成立侧；
//                      argc bit0 = 成立才跳，bit1 = 归纳变量在右侧，bit2 = 减法
constexpr uint8_t OP_CMP_BR = (uint8_t)LIR_OP_COUNT;
constexpr uint8_t OP_CMP_BR2 = (uint8_t)LIR_OP_COUNT + 1;
constexpr uint8_t OP_FOR_LOOP = (uint8_t)LIR_OP_COUNT + 2;
constexpr int S4_OP_COUNT = LIR_OP_COUNT + 3;

// 一个函数的可执行形态。
struct FuncCode {
    const LirFunction *f = nullptr;
    std::vector<Op> ops;
    int32_t nv = 0;      // = max(n_slots_v, n_bind_slots)
    int32_t nf = 0;      // = n_slots_f
    int32_t nbind = 0;   // = n_bind_slots
};

// 帧存储池的槽位（按 C++ 递归深度复用，容量只增不减 → 稳态零分配）。
struct FrameStore {
    std::vector<V16> v;
    std::vector<double> d;
};

// ---------------------------------------------------------------- 加载期变形
//
// 两个纯加载期变换，作用对象只有 Op 数组（不碰 LIR、不落产物）：
//   compactOps —— 剔除空转指令并重定向跳转目标
//   fuseOps    —— 把相邻/成环的高频指令折成一条融合指令
// 顺序上先压缩再融合：压缩会把「JMP 到下一条」判掉，这样融合判「循环头是否
// 还有别的入口」时才不会把预头的冗余跳转误当成真入口。

// 带 pc 目标的指令（压缩时要重定向 target / c）。
inline bool isPcBranch(uint8_t op) {
    return op == LIR_JMP || op == LIR_BR_IF || op == LIR_BR_IF_NOT ||
           op == LIR_BR_F || op == LIR_GUARD_NUM || op == LIR_GUARD_TYPE ||
           op == LIR_TRY_PUSH || op == OP_CMP_BR || op == OP_CMP_BR2 ||
           op == OP_FOR_LOOP;
}

// 纯空转指令：直译器对它们无副作用（GUARD_* 只服务 AOT 的去优化，
// ARENA_* 只服务 runtime 的临时分配，直译器两条都不用）。
inline bool isDeadOp(uint8_t op) {
    return op == LIR_NOP || op == LIR_GUARD_NUM || op == LIR_GUARD_TYPE ||
           op == LIR_ARENA_PUSH || op == LIR_ARENA_RESET;
}

void compactOps(std::vector<Op> &ops) {
    const int32_t n = (int32_t)ops.size();
    if (n == 0) return;
    std::vector<uint8_t> keep((size_t)n, 1);
    for (int32_t k = 0; k < n; k++) {
        const Op &o = ops[(size_t)k];
        if (isDeadOp(o.op)) {
            keep[(size_t)k] = 0;
        } else if (o.op == LIR_JMP) {
            if (o.target == k + 1 || o.target >= n) keep[(size_t)k] = 0;
        }
    }
    std::vector<int32_t> newIdx((size_t)n, 0);
    int32_t kept = 0;
    for (int32_t k = 0; k < n; k++)
        if (keep[(size_t)k]) newIdx[(size_t)k] = kept++;
    // map[i] = 从 i 起第一条保留指令的新下标（i == n → kept）
    std::vector<int32_t> map((size_t)n + 1, kept);
    {
        int32_t acc = kept;
        for (int32_t k = n; k >= 0; k--) {
            if (k < n && keep[(size_t)k]) acc = newIdx[(size_t)k];
            map[(size_t)k] = acc;
        }
    }
    std::vector<Op> out;
    out.reserve((size_t)kept);
    for (int32_t k = 0; k < n; k++) {
        if (!keep[(size_t)k]) continue;
        Op c = ops[(size_t)k];
        if (isPcBranch(c.op)) {
            // 先做一次跳转线程：目标若仍是一条 JMP 就继续前推（JMP 无副作用，
            // 等价于直达）。上限 8 步而不是 n：常见形态是「JMP 到一条 JMP」，
            // 8 步足够塌平；设成 n 会让长跳转链退化成 O(n²) 的加载期开销。
            // 提前收手只是运行期多一次派发，语义不变。
            int32_t t = c.target;
            for (int step = 0; step < 8; step++) {
                if (t < 0 || t >= n || !keep[(size_t)t]) break;
                if (ops[(size_t)t].op != LIR_JMP) break;
                t = ops[(size_t)t].target;
            }
            c.target = (t >= 0 && t <= n) ? map[(size_t)t] : (t < 0 ? 0 : kept);
            if (c.op == OP_CMP_BR2 || c.op == OP_FOR_LOOP) {
                int32_t t2 = c.c;
                for (int step = 0; step < 8; step++) {
                    if (t2 < 0 || t2 >= n || !keep[(size_t)t2]) break;
                    if (ops[(size_t)t2].op != LIR_JMP) break;
                    t2 = ops[(size_t)t2].target;
                }
                c.c = (t2 >= 0 && t2 <= n) ? map[(size_t)t2] : (t2 < 0 ? 0 : kept);
            }
        }
        out.push_back(c);
    }
    ops.swap(out);
}

inline bool isCmpPred(int32_t p) { return p >= 7 && p <= 12; }

void fuseOps(std::vector<Op> &ops, const std::vector<LirConstVal> &pool) {
    const int32_t n = (int32_t)ops.size();
    if (n < 2) return;

    // 入口集合：谁都不许跳进融合体内部（TRY_PUSH 的 landing 点也算入口，
    // 否则 handler 会落到已被折掉的指令上）。
    std::vector<uint8_t> isTarget((size_t)n + 1, 0);
    for (const Op &o : ops) {
        if (!isPcBranch(o.op) && o.op != LIR_GUARD_NUM && o.op != LIR_GUARD_TYPE)
            continue;
        if (o.target >= 0 && o.target < n) isTarget[(size_t)o.target] = 1;
    }

    // ---- Pass 1：CMP + BR (+JMP) ----
    //
    // 融合体**仍然把比较结果写回 dst 槽**（不做活跃性推理，因此不需要证明
    // 「这个临时量之后没人读」）。于是变换的正确性只依赖结构事实：
    // 这一条分支读的正是上一条指令刚写的那个槽，两者之间没有任何指令 ——
    // 逐条执行与融合执行可观察行为逐字相同。省下来的纯粹是一次派发。
    for (int32_t p = 0; p + 1 < n; p++) {
        Op &c = ops[(size_t)p];
        if (c.op != LIR_ARITH_GEN || !isCmpPred(c.pred)) continue;
        const int32_t s = c.dst;
        if (s < 0) continue;
        Op &b = ops[(size_t)p + 1];
        if (b.op != LIR_BR_IF && b.op != LIR_BR_IF_NOT) continue;
        if (b.a != s || isTarget[(size_t)p + 1]) continue;
        const int32_t isIf = (b.op == LIR_BR_IF) ? 1 : 0;
        if (p + 2 < n && ops[(size_t)p + 2].op == LIR_JMP &&
            !isTarget[(size_t)p + 2]) {
            Op f;
            f.op = OP_CMP_BR2;
            f.a = c.a;
            f.b = c.b;
            f.dst = s;
            f.pred = c.pred;
            f.target = b.target;
            f.c = ops[(size_t)p + 2].target;
            f.argc = isIf;
            ops[(size_t)p] = f;
            ops[(size_t)p + 1].op = LIR_NOP;
            ops[(size_t)p + 2].op = LIR_NOP;
            p += 2;
            continue;
        }
        Op f;
        f.op = OP_CMP_BR;
        f.a = c.a;
        f.b = c.b;
        f.dst = s;
        f.pred = c.pred;
        f.target = b.target;
        f.argc = isIf;
        ops[(size_t)p] = f;
        ops[(size_t)p + 1].op = LIR_NOP;
        p += 1;
    }

    // ---- Pass 2：把「自增 + 回边」折成一条 FOR_LOOP ----
    //
    // 循环在 LIR 里的样子是：`head: cmp(i,n) + br + jmp`（Pass 1 已折成 CMP_BR2）
    // 与 `body: ...; i = i ± k; JMP head`。这里把尾部 `[±k, JMP]` 折成一条
    // FOR_LOOP，它**自己再做一次比较与分支**（把循环头那份判定复制过来），
    // 而循环头 ops[H] **原样保留**给「首次进入」和 `continue` 用。
    //
    // 为什么复制判定而不是删掉循环头：循环头几乎总是同时被「落空进入」
    // （前一条指令非跳转）和「回边」两条路径到达，删掉它会切断入口。
    // 复制一份判定的代价是每个循环多一次执行（首轮），收益是每轮少 2 次派发。
    //
    // 于是热路径变成：`body(1 条) + FOR_LOOP(1 条)`，与 Lua 的
    // `ADD + FORLOOP` 同量级（原来是 6~7 条派发）。
    for (int32_t p = 0; p + 1 < n; p++) {
        const Op &st = ops[(size_t)p];
        if (st.op != LIR_ARITH_GEN) continue;
        // 【可鉴符】typed 整数的 ± 带 checked 判定，不能被折进 FOR_LOOP
        // （融合体自带算术，会把溢出检查吃掉 —— 三档契约就不成立了）。
        if (st.natcheck != 0) continue;
        if (st.pred != LOP_ADD && st.pred != LOP_SUB) continue;
        if (st.dst != st.a || st.b < 0) continue;   // 必须 in-place 且带常量槽
        const Op &jm = ops[(size_t)p + 1];
        if (jm.op != LIR_JMP) continue;
        const int32_t H = jm.target;
        if (H < 0 || H >= n) continue;
        if (isTarget[(size_t)p + 1]) continue;      // 有人跳进这条回边 → 不能折
        const Op &cb = ops[(size_t)H];
        if (cb.op != OP_CMP_BR2) continue;          // 循环头得是「比较+双目标分支」
        if (H == p || H == p + 1) continue;
        int32_t side = -1;
        if (cb.a == st.dst) side = 0;
        else if (cb.b == st.dst) side = 1;
        if (side < 0) continue;
        const int32_t other = (side == 0) ? cb.b : cb.a;
        if (other < 0 || other == st.dst || other == st.b) continue;

        Op f;
        f.op = OP_FOR_LOOP;
        f.dst = st.dst;        // 归纳变量
        f.a = other;           // 比较的另一侧
        f.b = st.b;            // 步长常量槽
        f.nargs = cb.dst;      // 比较结果槽（照写，不做活跃性推理）
        f.pred = cb.pred;
        f.target = cb.target;  // 循环头「成立侧」目标
        f.c = cb.c;            // 循环头「不成立侧」目标
        f.argc = (cb.argc & 1) | (side == 1 ? 2 : 0) | (st.pred == LOP_SUB ? 4 : 0);

        // 步长常量若来自紧邻的 CONST_VAL，就连它一起折进来（每轮再省 1 次派发：
        // `for(i in N){ s += i }` 因此只剩「body + FOR_LOOP」两条）。
        //
        // 全部正确性要点：融合体**照旧把常量写回原槽**（slot(b) = imm），
        // 位置也与原 CONST_VAL 相同。所以这一步不需要任何活跃性推理 —— 就算
        // 还有别处读这个槽，读到的仍是同一个值；就算有人「跳进」原来那条
        // CONST_VAL，压缩后也会落到 FOR_LOOP 上，同样先写后算。
        if (p > 0 && ops[(size_t)p - 1].op == LIR_CONST_VAL &&
            ops[(size_t)p - 1].dst == st.b && ops[(size_t)p - 1].a >= 0 &&
            (size_t)ops[(size_t)p - 1].a < pool.size()) {
            const LirConstVal &cv = pool[(size_t)ops[(size_t)p - 1].a];
            if (cv.kind == LirConstVal::Kind::Int && !cv.big) {
                f.argc |= 8 | 16;             // 内联成立即数 + 整数
                f.imm = (double)cv.i;
                ops[(size_t)p - 1].op = LIR_NOP;
            } else if (cv.kind == LirConstVal::Kind::Float) {
                f.argc |= 8;                  // 内联成立即数（浮点）
                f.imm = cv.f;
                ops[(size_t)p - 1].op = LIR_NOP;
            }
        }
        ops[(size_t)p] = f;
        ops[(size_t)p + 1].op = LIR_NOP;
    }
}

class Interp;

namespace {

// 纯常量槽且常量为整数（与 cgen::nativeConstOperand / isConstSlot 同判据）：
// 每个写点都是 CONST_VAL 或从常量槽 MOV 而来，且最终常量是整数。
bool lirIntConstSlot(const LirFunction *f, const std::vector<LirConstVal> &pool,
                     int32_t s, int depth = 0) {
    if (depth > 8 || s < 0) return false;
    if (((uint32_t)s) & (LIR_GLOBAL_BIT | LIR_UPVAL_BIT)) return false;
    int32_t idx = -1;
    bool sawConst = false;
    bool sawDef = false;
    for (const LirInstr &in : f->instrs) {
        if (in.op == LIR_CONST_VAL && in.dst == s) {
            if (sawConst && in.a != idx) return false;   // 多个不同常量
            sawConst = true;
            sawDef = true;
            idx = in.a;
            continue;
        }
        if (in.op == LIR_MOV_V && in.dst == s && in.a != s) {
            sawDef = true;
            if (!lirIntConstSlot(f, pool, in.a, depth + 1)) return false;
            continue;
        }
        if (in.dst == s) return false;   // 其它写点 → 不是纯常量
    }
    // 无写点（形参绑定等）→ 不是常量；只经 MOV 链 → 已由递归判定。
    if (!sawConst) return sawDef;
    if (idx < 0 || (size_t)idx >= pool.size()) return false;
    const LirConstVal &cv = pool[(size_t)idx];
    return cv.kind == LirConstVal::Kind::Int && !cv.big;
}

}  // namespace

Interp *g_interp = nullptr;
std::vector<std::string> g_cloNames(kS4MaxClo);
// 方法 thunk 槽 → 函数名。注意 mid 按**方法名**全局编号（value 在 Point/
// Counter/Summer 里同 mid），必须按 (类, mid) 分配独立 thunk 槽。
std::vector<std::string> g_methodNames(kS4MaxClo);
V16 g_thrown = qotrt_none_v();

// 闭包/方法入口 thunk 的实体放在 Interp 定义之后（g_interp->callThunk 需要
// 完整类型；提前定义会触发 "invalid use of incomplete type" 的实例化告警）。
void registerThunks();

// 执行期帧（栈上，小且 POD；真正的槽存储来自帧池）。
struct Frame {
    const FuncCode *fc = nullptr;
    QEnv *env = nullptr;
    V16 *v = nullptr;
    double *d = nullptr;
    int32_t nv = 0;
    int32_t nf = 0;
    // upvalue 词法层解析缓存（level 0..3）；ENV_NEW 时整体失效。
    QEnv *envCache[4] = {nullptr, nullptr, nullptr, nullptr};
    uint32_t envMask = 0;
};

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
        compile();            // Op 数组 + 闭包槽（必须先于 prepareTypeTables）
        prepareTypeTables();
        prepareGlobals();
        g_interp = this;
        const FuncCode *m = codeOf(&p_.main);
        if (m == nullptr) throw InterpError("interp: main missing");
        // 顶层：main 展开到最外层就是「未捕获 throw」，翻译成一次异常交给
        // runInterpBody 的诊断分支（文案/退出码与 AOT 逐字一致，未改）。
        call(m, nullptr, 0, 0, nullptr);
        return 0;
    }

    // thunk 回调（闭包/对象方法）
    void callThunk(int idx, V16 *ret, V16 *args, int argc, int depth, QEnv *env) {
        if (idx < 0 || idx >= kS4MaxClo || g_cloNames[(size_t)idx].empty())
            throw InterpError("closure thunk: bad index");
        const FuncCode *fc = cloTargets_[(size_t)idx];
        if (fc == nullptr) throw InterpError("closure thunk: missing function");
        *ret = call(fc, args, argc, depth, env);
    }
    void callMethodThunk(int idx, V16 *ret, V16 *args, int argc, int depth, QEnv *env) {
        if (idx < 0 || idx >= kS4MaxClo || g_methodNames[(size_t)idx].empty())
            throw InterpError("method thunk: bad index");
        const FuncCode *fc = methTargets_[(size_t)idx];
        if (fc == nullptr) throw InterpError("method thunk: missing function");
        *ret = call(fc, args, argc, depth, env);
    }

private:
    const LirProgram &p_;
    std::vector<V16> globals_;
    std::vector<int32_t> foffFlat_;
    std::vector<std::vector<QotCloFn>> mfns_;
    // [classIdx][mid] → 已解析的方法体（CALL_OMETHOD 直连用；nullptr = 缺）。
    // 与 qotrt_types[].mfns 同序同尺寸，但存的是 FuncCode* 而不是 thunk。
    std::vector<std::vector<const FuncCode *>> methCodes_;
    std::vector<QTypeDesc> types_;

    // ---- 加载期产物 ----
    std::deque<FuncCode> funcs_;                        // 下标 0 = main
    std::unordered_map<const LirFunction *, int> idOf_;  // 函数指针 → 下标
    std::vector<V16> constV_;                           // 常量池预装箱
    std::vector<int32_t> argPool_;                      // 全部实参槽表（只读）
    std::vector<const FuncCode *> cloTargets_{kS4MaxClo, nullptr};
    std::vector<const FuncCode *> methTargets_{kS4MaxClo, nullptr};

    // ---- 运行期状态 ----
    std::deque<FrameStore> frameStores_;
    std::vector<int32_t> handlers_;   // 全局处理器栈（各帧用 base 切分）
    int32_t poolTop_ = 0;             // C++ 递归深度 = 帧池键

    // ---------------------------------------------------------------- 加载期
    const FuncCode *codeOf(const LirFunction *f) const {
        auto it = idOf_.find(f);
        if (it == idOf_.end()) return nullptr;
        return &funcs_[(size_t)it->second];
    }

    static std::string_view ntName(const LirFunction &f, int idx) {
        if (idx < 0 || idx >= (int)f.name_table.size()) return std::string_view();
        return std::string_view(f.name_table[(size_t)idx]);
    }

    // 常量池 → 一次性装箱。字符串/字节串按「不可变 + shared=1」驻留
    // （与 runtime 的 1 字符驻留表完全同一前提：shared 挡住原地追加，
    // 多槽共享同一 QStr 在语言层不可观测），因此热循环里的字面量不再
    // 每次执行都堆分配。
    void buildConstPool() {
        constV_.assign(p_.const_pool.size(), qotrt_none_v());
        for (size_t k = 0; k < p_.const_pool.size(); k++) {
            const LirConstVal &cv = p_.const_pool[k];
            switch (cv.kind) {
                case LirConstVal::Kind::Bool:
                    constV_[k] = qotrt_bool(cv.b);
                    break;
                case LirConstVal::Kind::Int: {
                    if (!cv.big) {
                        constV_[k] = qotrt_int(cv.i);
                        break;
                    }
                    char *end = nullptr;
                    long long v = std::strtoll(cv.bigText.c_str(), &end, 10);
                    constV_[k] = (end && *end == '\0')
                                     ? qotrt_int(v)
                                     : qotrt_num(std::strtod(cv.bigText.c_str(), nullptr));
                    break;
                }
                case LirConstVal::Kind::Float:
                    constV_[k] = qotrt_num(cv.f);
                    break;
                case LirConstVal::Kind::Str:
                case LirConstVal::Kind::Bytes: {
                    V16 v = qotrt_str(cv.s.c_str(), (int)cv.s.size());
                    if (v.t == VT_STR && v.u.p != nullptr)
                        ((QStr *)v.u.p)->shared = 1;  // 只读常量：禁止原地追加
                    constV_[k] = v;
                    break;
                }
                // 常量池 None = QOT 的 null 字面量（VT_NULL），不是内部 VT_NONE。
                case LirConstVal::Kind::None:
                default:
                    constV_[k] = qotrt_null_v();
                    break;
            }
        }
    }

    // 建 Op 数组：常量装箱 + 调用目标预解析 + 闭包槽预分配 + 实参槽表池化。
    void compile() {
        buildConstPool();
        idOf_.clear();
        funcs_.clear();
        cloTargets_.assign(kS4MaxClo, nullptr);
        methTargets_.assign(kS4MaxClo, nullptr);
        g_cloNames.assign(kS4MaxClo, std::string());

        // 函数编号：main 优先，其余按 program.funcs 的 key 升序（与
        // LirProgram::allFuncs 同序，闭包槽分配因此确定可复现）。
        idOf_.emplace(&p_.main, 0);
        funcs_.emplace_back();
        int next = 1;
        for (const auto &kv : p_.funcs) {
            idOf_.emplace(&kv.second, next++);
            funcs_.emplace_back();
        }

        // 第一遍：闭包槽分配（按函数序 → 指令序，确定且与执行序无关）。
        // 旧实现是 MAKE_CLOSURE 执行时线性扫 256 槽找名字，这里一次性算清。
        std::unordered_map<std::string, int> cloSlot;
        int nextClo = 0;
        auto scanClosures = [&](const LirFunction *f) {
            for (const LirInstr &ins : f->instrs) {
                if (ins.op != LIR_MAKE_CLOSURE) continue;
                const std::string nm(ntName(*f, ins.func_idx));
                if (cloSlot.find(nm) != cloSlot.end()) continue;
                if (nextClo >= kS4MaxClo) throw InterpError("closure table full");
                const int slot = nextClo++;
                cloSlot.emplace(nm, slot);
                g_cloNames[(size_t)slot] = nm;
                const LirFunction *tgt = p_.findFunc(nm);
                cloTargets_[(size_t)slot] = tgt ? codeOf(tgt) : nullptr;
            }
        };
        scanClosures(&p_.main);
        for (const auto &kv : p_.funcs) scanClosures(&kv.second);

        // 实参槽表：先按总量 reserve 再切片 —— Op.args 记录的是 data() 偏移，
        // 中途扩容会让先前切片全部悬垂。
        size_t totalArgs = 0;
        for (const LirInstr &ins : p_.main.instrs) totalArgs += ins.args.size();
        for (const auto &kv : p_.funcs) {
            for (const LirInstr &ins : kv.second.instrs) totalArgs += ins.args.size();
        }
        argPool_.clear();
        argPool_.reserve(totalArgs);

        // 【可鉴符】槽的静态原生类型（局部/形参表 + 程序级全局表）。
        // 直译器的 typed 域判定与 AOT 同源：都只认「已证明为原生类型」的槽。
        const auto nativeTypeOfSlot = [&](const LirFunction *f, int32_t s) -> NativeType {
            if (s < 0) return NativeType::None;
            if (((uint32_t)s) & LIR_GLOBAL_BIT) {
                const int g = (int)(((uint32_t)s) & ~LIR_GLOBAL_BIT);
                if ((size_t)g < p_.globalNativeTypes.size()) {
                    return p_.globalNativeTypes[(size_t)g];
                }
                return NativeType::None;
            }
            if ((size_t)s < f->nativeSlotTypes.size()) return f->nativeSlotTypes[(size_t)s];
            return NativeType::None;
        };
        // 纯常量槽且常量为整数（与 cgen::nativeConstOperand 同判据）：
        // `int_div(a, 0)` 这类常量实参也要进 typed 域的除零判定。
        const auto typedIntOperand = [&](const LirFunction *f, int32_t s) -> bool {
            const NativeType t = nativeTypeOfSlot(f, s);
            if (t != NativeType::None && isNativeInteger(t)) return true;
            return lirIntConstSlot(f, p_.const_pool, s);
        };

        auto build = [&](const LirFunction *f, int idx) {
            FuncCode &fc = funcs_[(size_t)idx];
            fc.f = f;
            fc.nbind = f->n_bind_slots;
            fc.nv = f->n_slots_v > f->n_bind_slots ? f->n_slots_v : f->n_bind_slots;
            fc.nf = f->n_slots_f;

            // ---- 填充（1:1，未压缩）----
            const int32_t n = (int32_t)f->instrs.size();
            std::vector<Op> raw((size_t)n);
            for (int32_t pc = 0; pc < n; pc++) {
                const LirInstr &ins = f->instrs[(size_t)pc];
                if (ins.op >= LIR_OP_COUNT) {
                    // 派发表在加载期就要是「下标必然在界内」的，否则运行期
                    // 的间接跳转会跳到表外（= 未定义行为）。
                    throw InterpError("interp: bad LIR opcode " +
                                      std::to_string((int)ins.op));
                }
                Op &o = raw[(size_t)pc];
                o.op = ins.op;
                o.dst = ins.dst;
                o.a = ins.a;
                o.b = ins.b;
                o.c = ins.c;
                o.pred = ins.pred;
                o.target = ins.target;
                o.argc = ins.argc;
                o.imm = ins.imm;
                o.nargs = (int32_t)ins.args.size();
                if (!ins.args.empty()) {
                    const size_t base = argPool_.size();
                    argPool_.insert(argPool_.end(), ins.args.begin(), ins.args.end());
                    o.args = argPool_.data() + base;
                }
                switch (ins.op) {
                    case LIR_ARITH_GEN: {
                        // 【C】typed 整数 ± */乘：与 AOT 裸档同契约（溢出确定性中止）。
                        if (ins.pred >= 1 && ins.pred <= 3) {
                            const NativeType t = nativeTypeOfSlot(f, ins.dst);
                            if (t != NativeType::None && isNativeInteger(t) &&
                                typedIntOperand(f, ins.a) && typedIntOperand(f, ins.b)) {
                                o.natcheck = (uint8_t)t;
                            }
                        }
                        break;
                    }
                    case LIR_CALL_USER: {
                        const std::string nm(ntName(*f, ins.func_idx));
                        const LirFunction *callee = p_.findFunc(nm);
                        if (callee == nullptr && nm == f->name) callee = f;
                        o.callee = callee ? codeOf(callee) : nullptr;
                        break;
                    }
                    case LIR_CALL_BUILTIN: {
                        const std::string bn(ntName(*f, ins.name_idx));
                        o.builtin = builtinLookup(bn);
                        // 【C】typed 整数 int_div/int_mod：除零确定性中止（三档一致）。
                        if ((bn == "int_div" || bn == "int_mod") && ins.args.size() >= 2 &&
                            typedIntOperand(f, ins.args[0]) &&
                            typedIntOperand(f, ins.args[1])) {
                            o.natcheck = 1;
                        }
                        o.a = ins.name_idx;  // 仅供「未支持内建」诊断取名字
                        break;
                    }
                    case LIR_CALL_OMETHOD: {
                        const std::string nm(ntName(*f, ins.name_idx));
                        o.builtin = builtinLookup(nm);
                        const LirFunction *c = p_.findFunc(nm);
                        o.callee = c ? codeOf(c) : nullptr;
                        break;
                    }
                    case LIR_MAKE_CLOSURE: {
                        // pred 复用为闭包表槽（加载期已按名字分配好）。
                        auto it = cloSlot.find(std::string(ntName(*f, ins.func_idx)));
                        o.pred = (it != cloSlot.end()) ? it->second : -1;
                        break;
                    }
                    default:
                        break;
                }
            }

            // ---- 变形管线：压缩 → 融合 → 压缩 ----
            // 第一次压缩把 NOP / 「JMP 到下一条」判掉（SSA 重建基本块时会在
            // 块首块尾补这类空转，实测 fib 13 条 → 16 条），并重定向跳转目标；
            // 融合在**已经没有冗余跳转**的流上做，判「循环头是否还有别的入口」
            // 才不会被预头的 fall-through 跳转误判；融合后留下空洞，再压缩一次。
            // 全部是加载期一次性开销（每函数 O(n)），运行期只见到更短更胖的流。
            if (std::getenv("QOT_S4_NOFUSE") == nullptr) {
                compactOps(raw);
                fuseOps(raw, p_.const_pool);
                compactOps(raw);
            } else {
                compactOps(raw);
            }
            // 诊断：QOT_S4_DUMP_OPS=1 把加载后的 Op 流打到 stderr（含融合结果）。
            // 只用于「融合到底有没有命中」这类归因，不进任何产物。
            if (std::getenv("QOT_S4_DUMP_OPS") != nullptr) {
                std::fprintf(stderr, "=== <op-stream> %s  ops=%zu\n",
                             f->name.c_str(), raw.size());
                for (size_t k = 0; k < raw.size(); k++) {
                    const Op &o = raw[k];
                    const char *nm = (o.op < LIR_OP_COUNT) ? lirOpName(o.op)
                                                          : (o.op == OP_CMP_BR
                                                                 ? "CMP_BR"
                                                                 : (o.op == OP_CMP_BR2
                                                                        ? "CMP_BR2"
                                                                        : (o.op == OP_FOR_LOOP
                                                                               ? "FOR_LOOP"
                                                                               : "?")));
                    std::fprintf(stderr, "  %3zu: %-12s dst=%d a=%d b=%d c=%d pred=%d tgt=%d argc=%d nargs=%d\n",
                                 k, nm, o.dst, o.a, o.b, o.c, o.pred, o.target,
                                 o.argc, o.nargs);
                }
            }
            fc.ops.swap(raw);
        };
        build(&p_.main, 0);
        next = 1;
        for (const auto &kv : p_.funcs) build(&kv.second, next++);
    }

    // S4 的类型表与 cgen_out.cpp 同形：foff[全局 fid] → 偏移；
    // mfns[全局 mid] → thunk（thunk 再回到本解释器）。
    void prepareTypeTables() {
        const auto &meta = p_.objmeta;
        const int nf = std::max(1, meta.nfields);
        const int nm = std::max(1, meta.nmethods);
        g_methodNames.assign(kS4MaxClo, std::string());
        methTargets_.assign(kS4MaxClo, nullptr);
        int methodThunkIdx = 0;
        types_.clear();
        mfns_.clear();
        methCodes_.clear();
        methCodes_.reserve(meta.classes.size() + 1);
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
            std::vector<const FuncCode *> mcodes((size_t)nm, nullptr);
            for (const auto &mv : cls.methods) {
                auto it = meta.methodIds.find(mv.first);
                if (it != meta.methodIds.end() && it->second >= 0 && it->second < nm &&
                    methodThunkIdx < kS4MaxClo) {
                    const int mid = it->second;
                    const int slot = methodThunkIdx++;
                    g_methodNames[(size_t)slot] = mv.second;
                    mfns[(size_t)mid] = qot_method_fns[slot];
                    const LirFunction *mf = p_.findFunc(mv.second);
                    methTargets_[(size_t)slot] = mf ? codeOf(mf) : nullptr;
                    mcodes[(size_t)mid] = methTargets_[(size_t)slot];
                }
            }
            mfns_.push_back(std::move(mfns));
            methCodes_.push_back(std::move(mcodes));
            types_.push_back(QTypeDesc{cls.name.c_str(), (int)cls.fields.size(),
                                       foffFlat_.data() + (k * (size_t)nf),
                                       mfns_.back().data()});
        }
        if (types_.empty()) {
            types_.push_back(QTypeDesc{"", 0, nullptr, nullptr});
            methCodes_.push_back(std::vector<const FuncCode *>((size_t)nm, nullptr));
        }
        for (size_t k = 0; k < types_.size() && k < kS4MaxClo; k++)
            qotrt_types[k] = types_[k];
        qotrt_ntypes = (int)types_.size();
    }

    static bool isGlobal(int32_t s) { return (s & (int32_t)LIR_GLOBAL_BIT) != 0; }
    static bool isUpval(int32_t s) { return (s & (int32_t)LIR_UPVAL_BIT) != 0; }

    // 全局槽**一次性预铺**（与 prepareTypeTables 的 reserve 同款纪律）。
    // slot 对 global 槽是「按需取用」，而运行期任何一次扩容都可能让先前取到
    // 的 V16& 引用悬垂 —— `slot(dst) = slot(src)` 这种复制会读到已释放内存。
    // g++ -O2（Linux）上实测直接读到 tag=16 的野值，表现为「数组 for-in 首
    // 循环零次」（t13_foreach），MinGW（Windows）侥幸存活。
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

    // upvalue 词法层解析（level 0..3 走帧内缓存；更深的层现走链）。
    // 缓存失效点只有 ENV_NEW —— fr.env 在整个帧生命周期内只在那里改写。
    S4_INLINE QEnv *envAt(int level, Frame &fr) {
        if (S4_LIKELY(level < 4)) {
            const uint32_t bit = 1u << (uint32_t)level;
            if (S4_LIKELY((fr.envMask & bit) != 0)) return fr.envCache[(size_t)level];
            QEnv *e = fr.env;
            for (int l = 0; l < level && e != nullptr; l++) e = e->parent;
            fr.envCache[(size_t)level] = e;
            fr.envMask |= bit;
            return e;
        }
        QEnv *e = fr.env;
        for (int l = 0; l < level && e != nullptr; l++) e = e->parent;
        return e;
    }

    S4_INLINE V16 &slot(int32_t s, Frame &fr) {
        const uint32_t u = (uint32_t)s;
        if (S4_UNLIKELY(u & (uint32_t)LIR_GLOBAL_BIT)) {
            const int32_t k = (int32_t)(u & ~(uint32_t)(LIR_GLOBAL_BIT | LIR_UPVAL_BIT));
            if (S4_UNLIKELY(k < 0 || k > 1000000)) throw InterpError("bad global slot");
            // 运行期禁止扩容：扩容会让此前取到的 V16& 悬垂（= 静默 UB）。
            // prepareGlobals() 已按 LIR 元数据铺满，越界即是预扫漏项 —— 报错
            // 比读到野值强。
            if (S4_UNLIKELY((size_t)k >= globals_.size()))
                throw InterpError("bad global slot（未预分配，检查 prepareGlobals 扫描面）");
            return globals_[(size_t)k];
        }
        if (S4_UNLIKELY(u & (uint32_t)LIR_UPVAL_BIT)) {
            // 编码同 lir_cgen._upval_levels/_upval_idx：bit20-28 = 词法层，
            // 低 20 位 = 该层 env 的下标（此前误把整个位置当索引 → 1048576）。
            const int level = (int)((u >> 20) & 0x1FFu);
            const int32_t k = (int32_t)(u & 0xFFFFFu);
            QEnv *e = envAt(level, fr);
            if (S4_UNLIKELY(e == nullptr || k < 0 || k >= e->n)) {
                char msg[96];
                std::snprintf(msg, sizeof(msg),
                              "bad upval slot L%d/%d (env=%p n=%d)", level, (int)k,
                              (void *)e, e ? e->n : -1);
                throw InterpError(msg);
            }
            return e->a[k];
        }
        if (S4_UNLIKELY(u >= (uint32_t)fr.nv)) throw InterpError("bad local slot");
        return fr.v[u];
    }

    // 帧池取槽（deque 尾部插入不失效既有元素的引用；这里只取裸指针，更稳）。
    S4_INLINE FrameStore &storeAt(int32_t pf) {
        if (S4_UNLIKELY((size_t)pf >= frameStores_.size())) {
            do {
                frameStores_.emplace_back();
            } while ((size_t)pf >= frameStores_.size());
        }
        return frameStores_[(size_t)pf];
    }

    // 处理器栈的作用域闸：任何退出路径（正常 return / throw / 内部故障）
    // 都把本帧压入的 landing 点清干净，语义等于 C++ 栈展开。
    struct HandlerScope {
        std::vector<int32_t> &h;
        size_t base;
        ~HandlerScope() { h.resize(base); }
    };
    struct PoolScope {
        int32_t &t;
        ~PoolScope() { t--; }
    };

    // ---------------------------------------------------------------- 执行
    //
    // 【跨帧异常 = 状态码回传，不靠 C++ 异常栈展开】
    // 旧实现的每个调用点都是 `try { runFrame() } catch (QotThrow) { 有本帧
    // landing 点就地接管，否则 rethrow }`。一次跨 D 层的 throw 因此要付 D 次
    // C++ throw + D 次 catch + D 次 rethrow（实测 12.3 µs/层，D=800 时 9.1 ms），
    // 而 AOT 侧用 longjmp 是 O(1)（10.8 ns/层）——同一语言、同一产物、96 倍差。
    //
    // 改成状态码回传后，展开的代价是「每层一次 `if (status != Ok) return`」，
    // 与一次普通返回同量级；RUN_OK 分支恒不成立，对正常路径无成本。
    // C++ 异常只保留在**真正跨语言边界**的两处：原语回调（runtime 里的
    // qotrt_cb_* 调闭包）与顶层未捕获诊断。深度/内部故障仍是异常（罕见路径）。
    //
    // gather == nullptr：实参已由调用方解析成连续 V16 数组（thunk / 原语回调）。
    // gather != nullptr：实参是调用方的槽号表，直接落进被调帧的绑定槽
    //                    （CALL_USER / CALL_OMETHOD 直连路径，省掉实参数组中转）。
    RunStat runFrame(const FuncCode *fc, const V16 *args, const int32_t *gather,
                     Frame *caller, int argc, int depth, QEnv *env, V16 *out) {
        if (S4_UNLIKELY(fc == nullptr)) throw InterpError("call: null function");
        // 【统一深度契约】与 AOT 的 qotrt_max_depth 同源（默认 5000，
        // QOT_MAX_DEPTH 可覆盖）。不再有 500/5000 的分裂。
        if (S4_UNLIKELY(depth > qotrt_max_depth)) throw DepthError(depth, qotrt_max_depth);

        const int32_t pf = poolTop_++;
        PoolScope poolScope{poolTop_};
        FrameStore &st = storeAt(pf);
        if (S4_UNLIKELY(st.v.size() < (size_t)fc->nv)) st.v.resize((size_t)fc->nv);
        if (S4_UNLIKELY(st.d.size() < (size_t)fc->nf)) st.d.resize((size_t)fc->nf);

        Frame fr;
        fr.fc = fc;
        fr.env = env;
        fr.v = st.v.data();
        fr.d = st.d.data();
        fr.nv = fc->nv;
        fr.nf = fc->nf;

        // 槽初始化 = 未赋值局部量恒为 VT_NONE。定宽 16B 写，向量化后是几条
        // movups；不再有 resize/assign 的分配与零填。
        {
            const V16 nonev = qotrt_none_v();
            V16 *dst = fr.v;
            for (int32_t k = 0; k < fr.nv; k++) dst[k] = nonev;
        }
        {
            const int32_t nc = argc < fc->nbind ? argc : fc->nbind;
            if (nc > 0) {
                if (gather != nullptr) {
                    for (int32_t k = 0; k < nc; k++) fr.v[k] = slot(gather[k], *caller);
                } else {
                    for (int32_t k = 0; k < nc; k++) fr.v[k] = args[k];
                }
            }
        }

        const size_t hbase = handlers_.size();
        HandlerScope hscope{handlers_, hbase};
        // 展开时给 out 一个确定值（调用方在 Throw 分支不会读它，但避免
        // 「返回未初始化内存」的 UBSan/memcheck 噪声）。
        const V16 kNone = qotrt_none_v();
        *out = kNone;

        const Op *code = fc->ops.data();
        const int32_t nops = (int32_t)fc->ops.size();
        const LirFunction &fnmeta = *fc->f;
        int32_t pc = 0;
        // 取指主循环**不**套 try：THROW 就地派发到本帧 landing 点（不构造
        // 异常对象）；跨帧展开走 RunStat 状态码（见 runFrame 头注释）。
        // 只有原语回调边界还保留 C++ 异常。pc 因此不必为整条指令流承担
        // 异常存活的 spill/reload。
        // ---- 线程化派发（computed goto）----
        // 46 个 opcode 号段连续（0..45，见 lir.h），switch 在 -O2 下本来就落成
        // 跳转表；但每次派发仍要付「上界检查 + 间接跳」两次判断。换成标签
        // 数组的直接间接跳转后，派发只剩一次间接跳。kDisp 是 static const，
        // 标签地址是编译期常量 —— 没有运行期初始化，也没有线程安全问题。
        //
        // 派发约定：pc 恒为**当前**指令下标，o 恒指向它。
        //   S4_NEXT()      取下一条（越界 = 隐式 STOP）
        //   S4_GOTO(t)     跳到 t
        // 两者都把「取指 + 派发」合并在一次宏里，case 体不必自己管 pc。
        static const void *const kDisp[S4_OP_COUNT] = {
        &&L_LIR_CONST_F64,
        &&L_LIR_CONST_VAL,
        &&L_LIR_LOAD_F64,
        &&L_LIR_STORE_F64,
        &&L_LIR_MOV_V,
        &&L_LIR_MOV_F,
        &&L_LIR_ADD_F,
        &&L_LIR_SUB_F,
        &&L_LIR_MUL_F,
        &&L_LIR_DIV_F,
        &&L_LIR_MOD_F,
        &&L_LIR_POW_F,
        &&L_LIR_CMP_F,
        &&L_LIR_NEG_F,
        &&L_LIR_ARITH_GEN,
        &&L_LIR_UNARY_GEN,
        &&L_LIR_BR_IF_NOT,
        &&L_LIR_BR_IF,
        &&L_LIR_BR_F,
        &&L_LIR_JMP,
        &&L_LIR_RET_V,
        &&L_LIR_RET_F,
        &&L_LIR_CALL_USER,
        &&L_LIR_CALL_BUILTIN,
        &&L_BAD,
        &&L_LIR_CALL_DYNAMIC,
        &&L_LIR_INDEX_GET,
        &&L_LIR_INDEX_SET,
        &&L_LIR_MAKE_ARRAY,
        &&L_LIR_MAKE_DICT,
        &&L_BAD,
        &&L_LIR_STOP,
        &&L_LIR_NOP,
        &&L_LIR_GUARD_NUM,
        &&L_LIR_ARENA_PUSH,
        &&L_LIR_ARENA_RESET,
        &&L_LIR_THROW,
        &&L_LIR_TRY_PUSH,
        &&L_LIR_TRY_POP,
        &&L_LIR_ENV_NEW,
        &&L_LIR_MAKE_CLOSURE,
        &&L_LIR_THROWVAL,
        &&L_LIR_FIELD_GET,
        &&L_LIR_FIELD_SET,
        &&L_LIR_CALL_OMETHOD,
        &&L_LIR_GUARD_TYPE,
        &&L_OP_CMP_BR,
        &&L_OP_CMP_BR2,
        &&L_OP_FOR_LOOP
        };
#define S4_NEXT()                                                       \
    do {                                                                \
        pc++;                                                           \
        if (S4_UNLIKELY((uint32_t)pc >= (uint32_t)nops)) goto s4_done;   \
        o = &code[pc];                                                  \
        goto *kDisp[o->op];                                             \
    } while (0)
#define S4_GOTO(t)                                                      \
    do {                                                                \
        pc = (t);                                                       \
        if (S4_UNLIKELY((uint32_t)pc >= (uint32_t)nops)) goto s4_done;   \
        o = &code[pc];                                                  \
        goto *kDisp[o->op];                                             \
    } while (0)
// 「弹本帧最近的 landing 点并跳过去」—— THROW 与四个调用点的展开分支共用。
#define S4_GOTO_HANDLER()                                               \
    do {                                                                \
        const int32_t h_ = handlers_.back();                            \
        handlers_.pop_back();                                           \
        S4_GOTO(h_);                                                    \
    } while (0)

        const Op *o = code;
        pc = 0;
        // 空函数体（只有隐式 STOP）也要安全：先判长度，再取第一条。
        // 声明必须放在这条 goto 之前，否则「跳过初始化」是非法跳转。
        if (S4_UNLIKELY(nops <= 0)) goto s4_done;
        goto *kDisp[o->op];
        // 下面这个 switch 在 computed goto 下是**不可达**的死代码：保留它只为
        // 让 46 个 case 体（含它们的 L_* 标签）有一处唯一的书写位置 —— 这样
        // 「语义只有一份」不靠宏复制，也不靠人肉同步两份循环。
        switch (o->op) {
            case LIR_NOP: L_LIR_NOP:
            case LIR_GUARD_NUM: L_LIR_GUARD_NUM:
            case LIR_GUARD_TYPE: L_LIR_GUARD_TYPE:
            case LIR_ARENA_PUSH: L_LIR_ARENA_PUSH:
            case LIR_ARENA_RESET: L_LIR_ARENA_RESET:
                S4_NEXT();
            case LIR_TRY_PUSH: L_LIR_TRY_PUSH:
                handlers_.push_back(o->target);
                S4_NEXT();
            case LIR_TRY_POP: L_LIR_TRY_POP:
                // 只允许弹**本帧**压入的 landing 点。用 hbase 判定而不是
                // `!empty()`：处理器栈现在是全解释器共享的一条，`!empty()`
                // 在「本帧没压过任何点」时会把调用方的点弹掉。
                if (S4_LIKELY(handlers_.size() > hbase)) handlers_.pop_back();
                S4_NEXT();
            case LIR_THROW: L_LIR_THROW:
                g_thrown = slot(o->a, fr);
                if (S4_UNLIKELY(handlers_.size() == hbase)) {
                    // 本帧没有 landing 点 → 以状态码上抛（不再 throw：见
                    // runFrame 头注释）。HandlerScope/PoolScope 在 return 时
                    // 自动把本帧的 landing 点与帧池键归还。
                    return RunStat::Throw;
                }
                S4_GOTO_HANDLER();
            case LIR_THROWVAL: L_LIR_THROWVAL:
                slot(o->dst, fr) = g_thrown;
                S4_NEXT();
            case LIR_CONST_F64: L_LIR_CONST_F64:
                fr.d[(size_t)o->dst] = o->imm;
                S4_NEXT();
            case LIR_CONST_VAL: L_LIR_CONST_VAL: {
                // 常量池在加载期已装箱；越界 → null 字面量（同旧行为）
                const size_t k = (size_t)(uint32_t)o->a;
                slot(o->dst, fr) = (o->a >= 0 && k < constV_.size()) ? constV_[k]
                                                                  : qotrt_null_v();
                S4_NEXT();
            }
            case LIR_MOV_V: L_LIR_MOV_V: {
                const V16 src = slot(o->a, fr);
                slot(o->dst, fr) = src;
#ifdef QOT_S4_TRACE
                if (std::getenv("QOT_S4_TRACE"))
                    std::fprintf(stderr, "[s4] MOV dst=%d src=%d t=%d p=%p\n",
                                 (int)o->dst, (int)o->a, (int)src.t, src.u.p);
#endif
                S4_NEXT();
            }
            case LIR_MOV_F: L_LIR_MOV_F:
                fr.d[(size_t)o->dst] = fr.d[(size_t)o->a];
                S4_NEXT();
            case LIR_ARITH_GEN: L_LIR_ARITH_GEN: {
                // 【C】typed 整数 ± 乘：先做 checked 判定（与裸档同契约）。
                if (S4_UNLIKELY(o->natcheck != 0)) {
                    qotrt_native_checked_arith((int)o->natcheck, o->pred, &slot(o->a, fr),
                                               &slot(o->b, fr));
                }
                // 直接就地算：qotrt_arith 的每一条分支都是「先读完 l/r
                // 再写 out」，因此 out 与 l/r 同槽（dst==a 等）也安全。
                qotrt_arith(o->pred, &slot(o->a, fr), &slot(o->b, fr), &slot(o->dst, fr));
#ifdef QOT_S4_TRACE
                if (std::getenv("QOT_S4_TRACE")) {
                    const V16 &r = slot(o->dst, fr);
                    std::fprintf(stderr, "[s4] ARITH op=%d dst=%d -> t=%d i=%lld d=%g\n",
                                 (int)o->pred, (int)o->dst, (int)r.t, (long long)r.u.i,
                                 r.u.d);
                }
#endif
                S4_NEXT();
            }
            case LIR_UNARY_GEN: L_LIR_UNARY_GEN:
                // qotrt_unary 同样先读 a 再写 out（两支都是）。
                qotrt_unary(o->pred, &slot(o->a, fr), &slot(o->dst, fr));
                S4_NEXT();
            case LIR_ADD_F: L_LIR_ADD_F: case LIR_SUB_F: L_LIR_SUB_F: case LIR_MUL_F: L_LIR_MUL_F:
            case LIR_DIV_F: L_LIR_DIV_F: case LIR_MOD_F: L_LIR_MOD_F: case LIR_POW_F: L_LIR_POW_F: {
                const double a = fr.d[(size_t)o->a], b = fr.d[(size_t)o->b];
                double r = 0.0;
                if (o->op == LIR_ADD_F) r = a + b;
                else if (o->op == LIR_SUB_F) r = a - b;
                else if (o->op == LIR_MUL_F) r = a * b;
                else if (o->op == LIR_DIV_F) r = qotrt_fdiv(a, b);
                else if (o->op == LIR_MOD_F) r = qotrt_fmod_(a, b);
                else r = std::pow(a, b);
                fr.d[(size_t)o->dst] = r;
                S4_NEXT();
            }
            case LIR_CMP_F: L_LIR_CMP_F: {
                const double a = fr.d[(size_t)o->a], b = fr.d[(size_t)o->b];
                bool r;
                if (o->pred == 7) r = a > b;
                else if (o->pred == 8) r = a < b;
                else if (o->pred == 9) r = a >= b;
                else if (o->pred == 10) r = a <= b;
                else if (o->pred == 11) r = a == b;
                else r = a != b;
                slot(o->dst, fr) = qotrt_bool(r);
                S4_NEXT();
            }
            case LIR_NEG_F: L_LIR_NEG_F:
                fr.d[(size_t)o->dst] = -fr.d[(size_t)o->a];
                S4_NEXT();
            case LIR_LOAD_F64: L_LIR_LOAD_F64: {
                // 数值判定取 qotrt_is_num_tag 口径：VT_NUM 直载 double，
                // **VT_INT 必须 cvtsi2sd**。把 INT payload 当「tag≠NUM →
                // 0.0」会让 2^63 这类真值比较成假（native.cpp 的组头硬化记的
                // 是同一个 p22 实证；C 后端的等价兜底由 cgen_fuse 的
                // guard+通用路径提供）。三后端因此同律。
                const V16 &s = slot(o->a, fr);
                fr.d[(size_t)o->dst] = (s.t == VT_NUM)
                                          ? s.u.d
                                          : (s.t == VT_INT ? (double)s.u.i : 0.0);
                S4_NEXT();
            }
            case LIR_STORE_F64: L_LIR_STORE_F64:
                slot(o->dst, fr) = qotrt_num(fr.d[(size_t)o->a]);
                S4_NEXT();
            case LIR_JMP: L_LIR_JMP:
                S4_GOTO(o->target);
            case LIR_BR_IF_NOT: L_LIR_BR_IF_NOT:
            case LIR_BR_IF: L_LIR_BR_IF: {
                V16 &a = slot(o->a, fr);
                const bool t = qotrt_truthy_str(&a) != nullptr;
                if (t == (o->op == LIR_BR_IF)) S4_GOTO(o->target);
                S4_NEXT();
            }
            case LIR_BR_F: L_LIR_BR_F: {
                const bool t = fr.d[(size_t)o->a] != 0.0;
                if (t == (o->pred == 0)) S4_GOTO(o->target);
                S4_NEXT();
            }
            case LIR_CALL_USER: L_LIR_CALL_USER: {
                const FuncCode *cf = o->callee;
                if (S4_UNLIKELY(cf == nullptr)) throw InterpError("call: null function");
                V16 r;
                if (S4_UNLIKELY(runFrame(cf, nullptr, o->args, &fr, o->nargs,
                                         depth + 1, fr.env, &r) != RunStat::Ok)) {
                    // 被调帧正在展开。本帧没有 landing 点就继续以状态码上抛
                    // （不再 throw —— 一次 throw 就是 1–3 µs，见 runFrame 头注）。
                    if (S4_UNLIKELY(handlers_.size() == hbase)) return RunStat::Throw;
                    S4_GOTO_HANDLER();
                }
                slot(o->dst, fr) = r;
                S4_NEXT();
            }
            case LIR_CALL_BUILTIN: L_LIR_CALL_BUILTIN: {
                BuiltinFn fnb = o->builtin;
                if (S4_UNLIKELY(fnb == nullptr))
                    throw InterpError("interp: unsupported builtin " +
                                      std::string(ntName(fnmeta, o->a)));
                V16 asBuf[64];
                const int n = o->nargs > 64 ? 64 : o->nargs;
                for (int k = 0; k < n; k++) asBuf[k] = slot(o->args[(size_t)k], fr);
                // 【C】typed 整数 int_div/int_mod：除零确定性中止（三档一致）。
                if (S4_UNLIKELY(o->natcheck != 0) && n >= 2) {
                    const std::string_view opnm = ntName(fnmeta, o->a);
                    qotrt_native_checked_divzero(&asBuf[0], &asBuf[1], opnm.data());
                }
                V16 r;
                try {
                    // 内建可能回调闭包（map/filter/sort 的 key …），此时闭包
                    // thunk 会把「展开」重新翻译成一次 QotThrow —— 这是唯一
                    // 必须保留 C++ 异常的边界（跨了 runtime 的 C 式帧）。
                    r = fnb(asBuf, n);
                } catch (const QotThrow &t) {
                    if (S4_UNLIKELY(handlers_.size() == hbase)) {
                        g_thrown = t.value;
                        return RunStat::Throw;
                    }
                    g_thrown = t.value;
                    S4_GOTO_HANDLER();
                }
                slot(o->dst, fr) = r;
#ifdef QOT_S4_TRACE
                if (std::getenv("QOT_S4_TRACE"))
                    std::fprintf(stderr, "[s4] BUILTIN argc=%d -> t=%d i=%lld d=%g p=%p\n",
                                 n, (int)r.t, (long long)r.u.i, r.u.d, r.u.p);
#endif
                S4_NEXT();
            }
            case LIR_ENV_NEW: L_LIR_ENV_NEW: {
                QEnv *parent = fr.env;
                fr.env = (o->a == 0) ? qotrt_env_link0(parent)
                                    : qotrt_env_new(o->a, parent);
                fr.envMask = 0;  // env 换了，词法层缓存整体失效
                slot(o->dst, fr) = qotrt_env_v(fr.env);
                S4_NEXT();
            }
            case LIR_MAKE_CLOSURE: L_LIR_MAKE_CLOSURE: {
                QEnv *ce = (o->a >= 0) ? qotrt_env_of(slot(o->a, fr)) : fr.env;
                slot(o->dst, fr) = qotrt_closure_new(o->pred, ce);
                S4_NEXT();
            }
            case LIR_CALL_DYNAMIC: L_LIR_CALL_DYNAMIC: {
                const V16 &callee = slot(o->a, fr);
                if (S4_UNLIKELY(callee.t != VT_CLOSURE))
                    throw InterpError("interp: call on non-closure");
                const QClosure *cl = (const QClosure *)callee.u.p;
                const int32_t fn = cl->fn;
                if (S4_UNLIKELY(fn < 0 || fn >= kS4MaxClo))
                    throw InterpError("interp: bad closure index");
                // 【单态镜像】闭包槽 → FuncCode 是**加载期确定的映射**：一个
                // 槽只对应一个函数名（scanClosures 按名字分配），所以这里
                // 不需要"第一次记住、之后命中"的内联缓存 —— 一次数组下标
                // 就是终态。原路径要走 qot_clo_fns[fn] → cloThunk<fn> →
                // callThunk（含 g_cloNames 空串检查）→ call → runFrame，四层
                // 间接；现在一步到位，实参也改走 gather（不再组 asBuf）。
                const FuncCode *cf = cloTargets_[(size_t)fn];
                if (S4_UNLIKELY(cf == nullptr))
                    throw InterpError("closure thunk: missing function");
                V16 out;
                if (S4_UNLIKELY(runFrame(cf, nullptr, o->args, &fr, o->nargs,
                                         depth + 1, cl->env, &out) != RunStat::Ok)) {
                    if (S4_UNLIKELY(handlers_.size() == hbase)) return RunStat::Throw;
                    S4_GOTO_HANDLER();
                }
                slot(o->dst, fr) = out;
                S4_NEXT();
            }
            case LIR_FIELD_GET: L_LIR_FIELD_GET: {
                V16 oval = slot(o->a, fr);
                V16 out = qotrt_null_v();
                if (oval.t == VT_OBJ) {
                    QObj *ob = (QObj *)oval.u.p;
                    const QTypeDesc &td = qotrt_types[ob->tid];
                    const int32_t off = (o->pred >= 0 && o->pred < p_.objmeta.nfields)
                                            ? td.foff[o->pred] : -1;
                    if (off >= 0) out = ob->a[off];
                }
                slot(o->dst, fr) = out;
                S4_NEXT();
            }
            case LIR_FIELD_SET: L_LIR_FIELD_SET: {
                V16 oval = slot(o->a, fr);
                if (oval.t == VT_OBJ) {
                    QObj *ob = (QObj *)oval.u.p;
                    const int32_t off = (o->pred >= 0 && o->pred < p_.objmeta.nfields)
                                            ? qotrt_types[ob->tid].foff[o->pred] : -1;
                    if (off >= 0) {
                        V16 v = slot(o->c, fr);
                        if (v.t == VT_NONE) v = qotrt_null_v();
                        ob->a[off] = v;
                    }
                }
                S4_NEXT();
            }
            case LIR_CALL_OMETHOD: L_LIR_CALL_OMETHOD: {
                V16 out = qotrt_null_v();
                const int32_t n = o->nargs;
                if (S4_LIKELY(n > 0) && slot(o->args[0], fr).t == VT_OBJ) {
                    // 对象接收者：类型表 + 方法 id 直接索引（O(1)）。查不到就是
                    // null（不回退内建/函数，与旧实现同律）。
                    //
                    // 【省掉 thunk 层】methCodes_[类型][mid] 是加载期算好的
                    // FuncCode*：原路径是 mfns[mid] → methThunk<slot> →
                    // callMethodThunk（含 g_methodNames 空串检查）→ call →
                    // runFrame，四层间接。直连以后连实参数组也不必组 ——
                    // gather 直接把调用方的槽写进被调帧的绑定槽。
                    const QObj *ob = (const QObj *)slot(o->args[0], fr).u.p;
                    const FuncCode *cf = (ob->tid >= 0 && ob->tid < (int32_t)methCodes_.size() &&
                                          o->pred >= 0 && o->pred < (int32_t)methCodes_[(size_t)ob->tid].size())
                                             ? methCodes_[(size_t)ob->tid][(size_t)o->pred]
                                             : nullptr;
                    if (S4_UNLIKELY(cf == nullptr)) {
                        // 与旧 thunk 路径同一诊断（方法名解析不到函数体）
                        if (o->pred >= 0 && o->pred < p_.objmeta.nmethods &&
                            ob->tid >= 0 && ob->tid < (int32_t)mfns_.size() &&
                            o->pred < (int32_t)mfns_[(size_t)ob->tid].size() &&
                            mfns_[(size_t)ob->tid][(size_t)o->pred] != nullptr)
                            throw InterpError("method thunk: missing function");
                        slot(o->dst, fr) = out;
                        S4_NEXT();
                    }
                    if (S4_UNLIKELY(runFrame(cf, nullptr, o->args, &fr, n,
                                             depth + 1, nullptr, &out) != RunStat::Ok)) {
                        if (S4_UNLIKELY(handlers_.size() == hbase)) return RunStat::Throw;
                        S4_GOTO_HANDLER();
                    }
                } else {
                    // 非对象接收者：先内建、再用户函数（旧实现同序）。
                    V16 asBuf[64];
                    const int m = n > 64 ? 64 : n;
                    for (int k = 0; k < m; k++) asBuf[k] = slot(o->args[(size_t)k], fr);
                    try {
                        if (o->builtin != nullptr) {
                            out = o->builtin(asBuf, m);
                        } else if (o->callee != nullptr) {
                            out = call(o->callee, asBuf, m, depth + 1, fr.env);
                        }
                    } catch (const QotThrow &t) {
                        if (S4_UNLIKELY(handlers_.size() == hbase)) {
                            g_thrown = t.value;
                            return RunStat::Throw;
                        }
                        g_thrown = t.value;
                        S4_GOTO_HANDLER();
                    }
                }
                slot(o->dst, fr) = out;
                S4_NEXT();
            }
            case LIR_INDEX_GET: L_LIR_INDEX_GET: {
                V16 cont = slot(o->a, fr), idx = slot(o->b, fr), out;
                qotrt_index_get(&cont, &idx, &out);
                slot(o->dst, fr) = out;
                S4_NEXT();
            }
            case LIR_INDEX_SET: L_LIR_INDEX_SET: {
                V16 cont = slot(o->a, fr), idx = slot(o->b, fr), val = slot(o->c, fr);
                qotrt_index_set(&cont, &idx, &val);
                S4_NEXT();
            }
            case LIR_MAKE_ARRAY: L_LIR_MAKE_ARRAY: {
                V16 out = qotrt_arr_new(o->argc > 4 ? o->argc : 4);
                for (int32_t k = 0; k < o->nargs; k++)
                    qotrt_arr_push((QArr *)out.u.p, slot(o->args[(size_t)k], fr));
                slot(o->dst, fr) = out;
                S4_NEXT();
            }
            case LIR_MAKE_DICT: L_LIR_MAKE_DICT: {
                V16 out = qotrt_dict_new();
                for (int k = 0; k < o->argc; k++) {
                    V16 key = slot(o->args[(size_t)(2 * k)], fr);
                    V16 val = slot(o->args[(size_t)(2 * k + 1)], fr);
                    if (key.t == VT_STR) {
                        QStr *kk = (QStr *)key.u.p;
                        *qotrt_dict_at((QDict *)out.u.p, kk->s, kk->len,
                                       qotrt_vhash(&key)) = val;
                    }
                }
                slot(o->dst, fr) = out;
                S4_NEXT();
            }
            case LIR_RET_V: L_LIR_RET_V: {
                V16 r = slot(o->a, fr);
                // QOT 源层没有"内部 NONE"这个值；未赋值槽回传按 null 口径
                // （AOT 的函数出口统一 qotrt_null_v()）。
                if (r.t == VT_NONE) r = qotrt_null_v();
                *out = r;
                return RunStat::Ok;
            }
            case LIR_RET_F: L_LIR_RET_F:
                *out = qotrt_num(fr.d[(size_t)o->a]);
                return RunStat::Ok;
            case LIR_STOP: L_LIR_STOP:
                return RunStat::Ok;   // out 已是 kNone
            // ---- 融合指令（加载期 fuseOps 产出，语义 = 原三段逐条执行的等价） ----
            case OP_CMP_BR: L_OP_CMP_BR: {
                // = ARITH_GEN(比较) + BR_IF[_NOT]；比较结果照样落槽（见 fuseOps）。
                V16 &r = slot(o->dst, fr);
                qotrt_arith(o->pred, &slot(o->a, fr), &slot(o->b, fr), &r);
                const bool t = qotrt_truthy_str(&r) != nullptr;
                if (t == (o->argc != 0)) S4_GOTO(o->target);
                S4_NEXT();
            }
            case OP_CMP_BR2: L_OP_CMP_BR2: {
                V16 &r = slot(o->dst, fr);
                qotrt_arith(o->pred, &slot(o->a, fr), &slot(o->b, fr), &r);
                const bool t = qotrt_truthy_str(&r) != nullptr;
                if (t == (o->argc != 0)) S4_GOTO(o->target);
                S4_GOTO(o->c);
            }
            case OP_FOR_LOOP: L_OP_FOR_LOOP: {
                // = ARITH(i ±= k) + JMP head + CMP/BR(-JMP)：自增、比较、双目标分支
                // 一次派发做完。比较结果照样写回 nargs 槽（不做活跃性推理）。
                V16 &dv = slot(o->dst, fr);
                V16 &sv = slot(o->b, fr);
                if (o->argc & 8) {
                    // 步长常量已内联：**照旧写回原槽**（原 CONST_VAL 的可观察
                    // 副作用一字不动），再拿它做自增。省掉的是那一次派发。
                    sv = (o->argc & 16) ? qotrt_int((long long)o->imm)
                                        : qotrt_num(o->imm);
                }
                qotrt_arith((o->argc & 4) ? LOP_SUB : LOP_ADD, &dv, &sv, &dv);
                V16 &rv = slot(o->nargs, fr);
                if (o->argc & 2)
                    qotrt_arith(o->pred, &slot(o->a, fr), &dv, &rv);
                else
                    qotrt_arith(o->pred, &dv, &slot(o->a, fr), &rv);
                const bool t = qotrt_truthy_str(&rv) != nullptr;
                if (t == ((o->argc & 1) != 0)) S4_GOTO(o->target);
                S4_GOTO(o->c);
            }
            default: L_BAD:
                throw InterpError("interp: unsupported LIR op " +
                                  std::string(lirOpName(o->op)));
        }   // switch (o->op) —— 死代码，见上方说明
    s4_done:
#undef S4_NEXT
#undef S4_GOTO
#undef S4_GOTO_HANDLER
        return RunStat::Ok;   // 指令流走完 = 隐式 STOP（out 已是 kNone）
    }

    // 通用入口（thunk / 原语回调）：实参已是连续 V16 数组。
    //
    // 这是**跨语言边界**（runtime 的 qotrt_cb_* → 闭包 thunk → 这里）。
    // runtime 侧用 C++ 异常/自己的 sjmp 处理 throw，所以这里把「展开」重新
    // 翻译成一次 QotThrow —— 一次 C++ 展开，而不是每层一次。
    V16 call(const FuncCode *fc, const V16 *args, int argc, int depth, QEnv *env) {
        V16 r;
        if (S4_UNLIKELY(runFrame(fc, args, nullptr, nullptr, argc, depth, env, &r) !=
                        RunStat::Ok)) {
            throw QotThrow{g_thrown};
        }
        return r;
    }
};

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

}  // namespace

BuiltinFn findBuiltin(const std::string &name) {
    return builtinLookup(std::string_view(name));
}

V16 s4ArgsGet() { return qotrt_arr_new(4); }

// 直译器的 runFrame() 是真实 C++ 递归（每层一帧 Frame + 大 switch 局部变量）。
// 深度上限 5000 时，默认 1MB 主线程栈会在到达 QOT 级检查之前就爆栈（实测
// dn(6000) = 0xC00000FD）。因此把执行体放到一个大栈工作线程上——与 Python
// 前端「求值器 QOT 级计数 + 大栈工作线程」的既定方案同构。QOT 级深度检查
// 仍是唯一契约；大栈只是让 5000 层真的跑得到那个检查点。
namespace {
struct RunCtx {
    const LirProgram *prog;
    int argc;
    char **argv;
    int rc;
};

void runInterpBody(RunCtx *ctx) {
    const LirProgram &prog = *ctx->prog;
    try {
        registerThunks();
        g_cloNames.assign(kS4MaxClo, std::string());
        Interp it(prog);
        ctx->rc = it.run(ctx->argc, ctx->argv);
    } catch (DepthError &d) {
        // 【统一诊断】与 AOT qotrt_fail_depth 逐字一致：同一句文案、同一退出码。
        std::fprintf(stderr, "[错误] [%d] 递归深度超限（depth=%d，上限 %d）\n",
                     QOT_ERR_RUNTIME, d.depth, d.limit);
        ctx->rc = QOT_EXIT_RUNTIME;
    } catch (QotThrow &t) {
        // F2 契约：未捕获 throw = 确定性致命；文案与 AOT qotrt_throw 逐字一致。
        V16 v = t.value;
        QBuf b = {nullptr, 0, 0};
        qotrt_to_str_value(&v, &b);
        std::fprintf(stderr, "[错误] [%d] 未捕获的 throw: %s\n",
                     QOT_ERR_UNCAUGHT, b.p ? b.p : "null");
        if (b.p) qotrt_xfree(b.p, b.cap);
        ctx->rc = QOT_EXIT_UNCAUGHT;
    } catch (const InterpError &e) {
        // 直译器内部故障走统一 [9000] 诊断面，不再裸 [interp]。
        std::fprintf(stderr, "[错误] [%d] %s\n", e.code, e.what());
        ctx->rc = e.exitCode;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[错误] [%d] %s\n", QOT_ERR_SYSTEM, e.what());
        ctx->rc = QOT_EXIT_RUNTIME;
    }
}
}  // namespace

// 大栈工作线程：5000 层 C++ 递归约需 32MB 栈。默认主线程 1MB 会先于 QOT 级
// 护栏爆栈，故统一在此扩栈。环境变量 QOT_S4_STACK_MB 可覆盖（默认 64MB）；
// 异常已在 runInterpBody 内部全部捕获，不跨线程边界传播。
int runInterp(const LirProgram &prog, int argc, char **argv) {
    RunCtx ctx{&prog, argc, argv, QOT_EXIT_RUNTIME};
    const char *smb = std::getenv("QOT_S4_STACK_MB");
    size_t stackBytes = 64u * 1024u * 1024u;
    if (smb != nullptr && *smb) {
        const long v = std::atol(smb);
        if (v > 0 && v <= 4096) stackBytes = (size_t)v * 1024u * 1024u;
    }
#if defined(_WIN32)
    // 用 promise/future 等待线程体完成，避免引入 windows.h（本 TU 独立的
    // 唯一目的就是避开 VARENUM 与 VT_* 枚举名冲突）。
    // 用 _beginthread（而非 _beginthreadex）：前者在线程函数返回时自动关闭
    // 线程句柄，后者要求显式 CloseHandle（会逼我们引入 windows.h）。
    struct ThreadArg {
        RunCtx *ctx;
        std::promise<void> *done;
    } arg{&ctx, nullptr};
    std::promise<void> done;
    std::future<void> fut = done.get_future();
    arg.done = &done;
    // _beginthread 的 stack_size 形参是 unsigned；QOT_S4_STACK_MB 上限 4096
    // 会溢出成 0（= 继承主线程 1MB 栈，必爆），这里显式拒绝。
    if (stackBytes > 0xFFFFFFFFu) {
        std::fprintf(stderr, "[错误] [%d] QOT_S4_STACK_MB 超出 Windows 线程栈上限\n",
                     QOT_ERR_SYSTEM);
        return QOT_EXIT_RUNTIME;
    }
    uintptr_t h = _beginthread(
        [](void *p) -> void {
            ThreadArg *ta = static_cast<ThreadArg *>(p);
            runInterpBody(ta->ctx);
            ta->done->set_value();
        }, static_cast<unsigned>(stackBytes), &arg);
    if (h == (uintptr_t)-1) {
        std::fprintf(stderr, "[错误] [%d] 无法创建直译器大栈线程\n", QOT_ERR_SYSTEM);
        return QOT_EXIT_RUNTIME;
    }
    fut.wait();
#else
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) {
        std::fprintf(stderr, "[错误] [%d] 无法初始化直译器线程属性\n", QOT_ERR_SYSTEM);
        return QOT_EXIT_RUNTIME;
    }
    const int arc = pthread_attr_setstacksize(&attr, stackBytes);
    if (arc != 0) {
        pthread_attr_destroy(&attr);
        std::fprintf(stderr, "[错误] [%d] 无法设置直译器栈大小 %zu 字节（errno=%d）\n",
                     QOT_ERR_SYSTEM, stackBytes, arc);
        return QOT_EXIT_RUNTIME;
    }
    pthread_t tid;
    if (pthread_create(&tid, &attr,
        [](void *p) -> void * { runInterpBody(static_cast<RunCtx *>(p)); return nullptr; },
        &ctx) != 0) {
        pthread_attr_destroy(&attr);
        std::fprintf(stderr, "[错误] [%d] 无法创建直译器大栈线程\n", QOT_ERR_SYSTEM);
        return QOT_EXIT_RUNTIME;
    }
    pthread_attr_destroy(&attr);
    pthread_join(tid, nullptr);
#endif
    return ctx.rc;
}

}  // namespace qotc
