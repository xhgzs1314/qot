// GENERATED FILE — DO NOT EDIT.
// 由 qotc/tools/gen_runtime_decl.py 从 qot_aot_runtime.h 生成。
#pragma once
#ifndef QOT_RT_SPLIT
#define QOT_RT_SPLIT 1
#endif
// ============================================================================
// QOT AOT 运行时
//
// 使用方式：lir_cgen.py 生成的程序源码 #include 本头文件，整个 exe 只编译一个 TU。
//
// 语义对齐铁律：
//   * 本文件每个 qotrt_* 函数都逐条对应字节码解释器（vm_executor.cpp / builtin.cpp）
//     的一个语义 handler；输出必须与 VM 逐字节一致，由 testing/run.py --suite native
//     与 A/B 差分长期守卫。
//   * 内存策略：Arena-free（只分配不释放，进程生命周期回收）——AOT exe 是整程序
//   * M-PERF 分配器：qotrt_xalloc/xfree size-class 池（本文件「分配器」节）。
//     程序级垃圾仍不回收；可证明所有权的临时量（qbuf 扩容旧块 / dict rehash
//     旧槽表 / 数组扩容旧块）经 xfree 进空闲表真实复用。大块直还 OS。
//   * 【字符串缓冲不变式】（字典键零拷贝借用与 1 字符缓存的安全性地基）：
//     一个 char 缓冲一旦成为某 QStr 的 s，就**永不释放、永不再写入**；
//     增长 = 分配新缓冲 + 迁移 + 重指（旧缓冲对别名保持旧字节）。
//     因此 (ptr,len) 视角永恒有效 —— 字典槽直接借用键缓冲（不再 strdup）。
// ============================================================================
// ---- QOT 统一错误契约（内联副本；与 qot_error_contract.h 数值必须一致）----
#ifndef QOT_ERR_SYNTAX
#define QOT_ERR_SYNTAX            1000
#define QOT_ERR_LEX               2000
#define QOT_ERR_RUNTIME           2000
#define QOT_ERR_UNCAUGHT          2001
#define QOT_ERR_TYPE_MISMATCH     2002
#define QOT_ERR_NOT_CALLABLE      2013
#define QOT_ERR_IO                3000
#define QOT_ERR_FILE_NOT_FOUND    3001
#define QOT_ERR_COMPILE           4000
#define QOT_ERR_COMPILE_TYPE      4001
#define QOT_ERR_QTC               4005
#define QOT_ERR_SYSTEM            9000
#define QOT_EXIT_OK               0
#define QOT_EXIT_USAGE            1
#define QOT_EXIT_COMPILE          2
#define QOT_EXIT_RUNTIME          3
#define QOT_EXIT_UNCAUGHT         4
#define QOT_EXIT_TIMEOUT          5
#define QOT_DEFAULT_MAX_DEPTH     5000
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <cstddef>
#include <setjmp.h>
#if !defined(_WIN32)
#include <csignal>
#endif


#if defined(_MSC_VER)
#include <intrin.h>
#define QOTRT_PREFETCH(p) _mm_prefetch(reinterpret_cast<const char *>(p), _MM_HINT_T0)
#elif defined(__GNUC__) || defined(__clang__)
#define QOTRT_PREFETCH(p) __builtin_prefetch(static_cast<const void *>(p), 0, 0)
#else
#define QOTRT_PREFETCH(p) ((void)(p))
#endif

// ---------------------------------------------------------------- Value
enum QotType : uint8_t
{
    VT_NONE = 0,
    VT_NULL = 1,
    VT_BOOL = 2,
    VT_NUM = 3,
    VT_STR = 4,
    VT_ARR = 5,
    VT_DICT = 6,
    //闭包 / 错误对象 / 激活环境（env 仅内部使用）
    VT_CLOSURE = 7,
    VT_ERR = 8,
    VT_ENV = 9,
    //最小对象模型的实例（QObj：固定布局 + 类型 id）
    VT_OBJ = 10,
    //【S3】i64 整数（追加在尾部：既有编号与 ABI 一位不动）。
    //  语义 = 「整数值的数」：与 VT_NUM 在语言层同属 number（type() 同为
    //  "number"），区别只在表示与精度。产生侧见 lir_cgen 的常量发射：
    //  字面量无小数点且落在 i64 → VT_INT；int ⊕ int 走 i64（溢出提升 NUM）。
    //  sizeof(V16) 不变（u.i 与 u.d 共用 8 字节）。
    VT_INT = 11
};

// F2 拷贝控制的字节化通道：volatile 成员的地址要先经 cv-void* 两段式
// 转换（g++ 把「reinterpret_cast 直接去掉 volatile」按错误处理）。
#define QRT_V16_U_BYTES(v) \
    (reinterpret_cast<char *>(const_cast<void *>( \
         static_cast<const volatile void *>(&(v).u))))

// 【S3】「数值」判定的唯一出口：凡是语言层把 VT_INT 当数字看的地方都走它。
// **不要**在 f 域（GUARD_NUM / LOAD_F64 / STORE_F64 / CMP_F）里用它 ——
// 那里的 VT_NUM 判定是「裸 double」的结构性保证。
extern bool qotrt_is_num_tag(int t);

// 精确双精度边界：|v| 一旦达到 2^53，double 不再能表示每个整数。
// 集成整数超出它就失去精确性 → 由调用点决定「降级为 VT_NUM」（= S3 的
// 溢出提升规则，与 int⊕int 溢出同一立场）。
#define QOTRT_I53 9007199254740992.0

struct V16
{
    uint8_t t;
    uint8_t pad[7];
    union
    {
        double d;
        long long i;
        void *p;
    } u;

    // try 函数的槽声明为 volatile（setjmp/longjmp 契约）。
    // 隐式拷贝控制对 volatile 左值/右值都不成立，这里补全一组：
    //   * 默认构造（声明了构造函数后必须显式保留）
    //   * 普通拷贝构造（= 声明任何构造函数后需显式给回）
    //   * 从 volatile 的转换构造（volatile 槽作右值：g[10] = s47）
    //   * volatile 限定的赋值（volatile 槽作左值：s41 = expr）
    // 全部逐成员拷贝；pad 无任何读取者不拷贝。/O2 下与平凡拷贝同价
    // （内联为一条 16B 搬运），基线由 --record 轮守卫。
    V16() = default;
    V16(const V16 &o)
    {
        t = o.t;
        char *du = QRT_V16_U_BYTES(*this);
        const char *su = QRT_V16_U_BYTES(o);
        std::memcpy(du, su, 8);
    }
    V16(const volatile V16 &o)
    {
        t = o.t;
        char *du = QRT_V16_U_BYTES(*this);
        const char *su = QRT_V16_U_BYTES(o);
        std::memcpy(du, su, 8);
    }
    V16 &operator=(const V16 &o)
    {
        t = o.t;
        char *du = QRT_V16_U_BYTES(*this);
        const char *su = QRT_V16_U_BYTES(o);
        std::memcpy(du, su, 8);
        return *this;
    }
    V16 &operator=(const V16 &o) volatile
    {
        t = o.t;
        char *du = QRT_V16_U_BYTES(*this);
        const char *su = QRT_V16_U_BYTES(o);
        std::memcpy(du, su, 8);
        return *const_cast<V16 *>(this);
    }
    // volatile 槽作右值的赋值（`g[10] = s47;` / `a[0] = s48;`）：
    // const volatile 引用可【直接绑定】volatile 左值，免去转换序列
    V16 &operator=(const volatile V16 &o)
    {
        t = o.t;
        char *du = QRT_V16_U_BYTES(*this);
        const char *su = QRT_V16_U_BYTES(o);
        std::memcpy(du, su, 8);
        return *this;
    }
    V16 &operator=(const volatile V16 &o) volatile
    {
        t = o.t;
        char *du = QRT_V16_U_BYTES(*this);
        const char *su = QRT_V16_U_BYTES(o);
        std::memcpy(du, su, 8);
        return *const_cast<V16 *>(this);
    }
};
#undef QRT_V16_U_BYTES
// 裸档：避免 V16 拷贝赋值触发 IPA 内联；逐成员拷贝 t+u 与 V16 拷贝控制等价。
#define QOTRT_V16_U_BYTES(v) \
    (reinterpret_cast<char *>(const_cast<void *>( \
         static_cast<const volatile void *>(&(v).u))))
#define QOTRT_COPY_V16(dst, src) do { \
    (dst).t = (src).t; \
    std::memcpy(QOTRT_V16_U_BYTES(dst), \
                (const char *)QOTRT_V16_U_BYTES(src), 8); \
} while (0)


// QOT 裸档直接赋值宏：绕过 qotrt_int/num/bool 的 IPA 内联放大（语义与构造器逐位一致）。
#define QOTRT_SET_INT(dst, v) do { (dst).t = VT_INT; (dst).u.i = (long long)(v); } while (0)
#define QOTRT_SET_NUM(dst, v) do { (dst).t = VT_NUM; (dst).u.d = (double)(v); } while (0)
#define QOTRT_SET_BOOL(dst, v) do { (dst).t = VT_BOOL; (dst).u.d = (v) ? 1.0 : 0.0; } while (0)
#define QOTRT_SET_NONE(dst) do { (dst).t = VT_NONE; (dst).u.p = nullptr; } while (0)
#define QOTRT_SET_NULL(dst) do { (dst).t = VT_NULL; (dst).u.p = nullptr; } while (0)

// ---------------------------------------------------------------- QStr（M-PERF 布局）
// len/cap/s 语义不变；新增：hash 缓存（T-33 的 qotrt 版，VM StringBox 同能力）
// 与 shared 标志。QStr 头 = 32B（含填充），走池分配。
//   * shared=1 的串（常量池 / 1 字符缓存 / dict_keys 借用视图）内容永不变更，
//     追加快路径必须对它退全量拷贝；
//   * shared=0 的串仍可能被别名持有（V16 值拷贝无引用计数），原地追加只允许
//     发生在 cgen 追加资格分析证明「本槽独占」的槽位上（lir_cgen.py），shared
//     位是运行期第二道闸。
struct QStr
{
    int32_t len;
    int32_t cap;           // 私有追加预算（≥len；shared 串恒 == len）
    char *s;               // NUL 结尾；len 为字节数（不含 NUL）
    mutable uint64_t hash; // 0 = 尚未计算
    uint8_t shared;
};

struct QArr
{
    int32_t len;
    int32_t cap;
    V16 *a;
};


struct QDictSlot
{
    // 四个标量凑满 8B 头（顺序不能动：k 与 v 都要 8 字节对齐，标量必须
    // 排在前面才能把两段 padding 吃掉 —— 这 8B 就是 40B 与 32B 的全部差别）。
    uint64_t h; // 0=空 1=墓碑 >=2 有效
    uint32_t klen; // 真实键长
    uint32_t inl;  // 1=键内联在 k.inl；0=外部借用 k.ext
    union
    {
        char *ext;   // inl==0：借用键缓冲（见文件头不变式）
        char inl[8]; // inl==1：键内容内联（随槽进同一条 cache line）
    } k;
    V16 v;
};

struct QDict
{
    int32_t size;
    int32_t cap; // 2 的幂
    int32_t mask;
    int32_t grow_at; // 【PROMAX-D1】size 到达即 grow（= cap*5/8-1；替代每次插入的乘法比较，逐位等价）
    QDictSlot *slots;
};

// 构造函数不再 memset 整个 V16：pad 字节无任何读取者（值语义只看 t 与 u），
// memset 16B 在热路径装箱（每轮 push/累加各一次）上是可测量开销。
extern V16 qotrt_null_v();
extern V16 qotrt_none_v();
extern V16 qotrt_num(double d);
// 【S3】i64 装箱：整数字面量 / 整数运算结果 / 整数内建返回值的唯一入口。
extern V16 qotrt_int(long long i);
// 【S3】i64 有/无符号溢出检测（+ - *）：溢出 = "提升为 VT_NUM"，不是错误。
// g++/clang 用内建（编译成 add/jo 一条），其它编译器走保守的边界判定
// （只在本仓的非 GCC 工具链上生效，正确性与内建一致）。
#if defined(__GNUC__) || defined(__clang__)
extern bool qotrt_ovf_add(long long a, long long b, long long *r);
extern bool qotrt_ovf_sub(long long a, long long b, long long *r);
extern bool qotrt_ovf_mul(long long a, long long b, long long *r);
#else
#define QOTRT_I64_MAX 9223372036854775807LL
#define QOTRT_I64_MIN (-QOTRT_I64_MAX - 1LL)
extern bool qotrt_ovf_add(long long a, long long b, long long *r);
extern bool qotrt_ovf_sub(long long a, long long b, long long *r);
extern bool qotrt_ovf_mul(long long a, long long b, long long *r);
#endif
// 【S3】「取数值为 double」的唯一出口（混合运算 / 打印 / 比较 / 内建入参）。
// 注意 f 域不用它：那里只认 VT_NUM（结构性保证裸 double）。
extern double qotrt_to_d(const V16 *v);

// 【S3】下标 / 长度 / 句柄位的整数值取用：超出 i64 域或 NaN → false
// （调用方按「越界」定价给 null —— 与旧的 `(int)double` 越界行为一致，
//  但不再有 C 的越界转换 UB）。
extern bool qotrt_idx_of(const V16 *v, long long *out);
extern V16 qotrt_bool(bool b);

// ---------------------------------------------------------------- 分配器（M-PERF）
// size-class 空闲表 + bump 段。只解决「分配本身贵」（裸 malloc ~100ns/次），
// 不引入 GC/RC —— 那是 B3b 长跑泄漏判定定案后的决策（§6.3.1：禁止先写 GC 再测）。
//   * 类尺寸（≤6144B）：空闲表 O(1) 复用，段内 bump 进货（256KB 段）；
//   * 大块：直通 malloc/free（Windows 对大块走 VirtualAlloc，free 直还 OS）——
//     数组/字典扩容的旧块因此能真实还给系统，压低扩容期提交峰值；
//   * 单线程假设：qotrt 运行期是单线程执行模型（与现状一致），不加锁。
// QOTNative：hex 查找表提升到文件作用域（原为函数内 static，宏翻转安全化）
static const char *qotrt_hexd_lower = "0123456789abcdef";
static const char *qotrt_hexd_upper = "0123456789ABCDEF";

static const int QSC_N = 18;
static const size_t QSC_SIZE[QSC_N] = {
    16, 24, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 3072, 4096, 6144
};

struct QotrtPool
{
    void* free_list[QSC_N];
    char* slab;
    size_t slab_left;
};

#ifdef QOT_RT_SPLIT
extern QotrtPool qotrt_pool;
#else
static QotrtPool qotrt_pool = {{0}, nullptr, 0};
#endif

// 循环 arena 回收栈（见下方 qotrt_arena_push/pop 注释；前置声明供
// qotrt_xfree 查 arena 深度 —— arena 区间内释放直接丢弃，防双重分配）。
struct QotrtArenaMark
{
    char *slab;
    size_t left;
    char *id; // push 时的 slab 身份（pop 侧判断是否发生过 slab 进货，仅 debug 扫描用）
};

#ifdef QOT_RT_SPLIT
extern QotrtArenaMark qotrt_arena_stack[8];
#else
static QotrtArenaMark qotrt_arena_stack[8];
#endif
#ifdef QOT_RT_SPLIT
extern int qotrt_arena_sp;
#else
static int qotrt_arena_sp = 0;
#endif

// ---- 1 字符串驻留表----

struct QotrtCharIntern
{
    QStr q;       // len=1 cap=1 shared=1 hash 惰性计算
    char buf[2];  // {c, '\0'}；q.s 指向它
};
static QotrtCharIntern qotrt_char_intern[256];
struct QotrtCharInternInit
{
    QotrtCharInternInit()
    {
        for (int i = 0; i < 256; i++)
        {
            QStr *q = &qotrt_char_intern[i].q;
            q->len = 1;
            q->cap = 1;
            q->hash = 0;
            q->shared = 1;
            qotrt_char_intern[i].buf[0] = static_cast<char>(i);
            qotrt_char_intern[i].buf[1] = 0;
            q->s = qotrt_char_intern[i].buf;
        }
    }
};
static QotrtCharInternInit qotrt_char_intern_init;


struct QotrtScLut
{
    // 大小 = QSC_SIZE[QSC_N-1] + 1 = 6145。字面量直写：MSVC 下 const 数组的
    // 下标访问（QSC_SIZE[17]）不是整型常量表达式，不能做数组边界。
    uint8_t v[6145]; // [0..6144] → 类索引 0..17
    QotrtScLut()
    {
        int ci = 0;
        for (size_t n = 0; n <= QSC_SIZE[QSC_N - 1]; n++)
        {
            while (ci < QSC_N - 1 && n > QSC_SIZE[ci])
                ci++;
            v[n] = static_cast<uint8_t>(ci);
        }
    }
};
static QotrtScLut qotrt_sc_lut;

extern int qotrt_sc_index(size_t n);

#ifdef QOT_RT_POOL_DEBUG
struct QrtDbgEnt
{
    void *p;
    size_t n;
    void *site;   // xalloc 调用点返回地址
    void *caller; // xalloc 调用者的调用点（RA1）
};
static QrtDbgEnt qotrt_dbg_tab[1 << 16];
static const void *QRT_DBG_TOMB = (const void *)(size_t)1; // 墓碑（防探针断链）
extern size_t qotrt_dbg_idx(void *p);
extern void qotrt_dbg_add(void *p, size_t n, void *site, void *caller);
extern size_t qotrt_dbg_take(void *p, void **site, void **caller);
#endif

extern void* qotrt_xalloc(size_t n);
extern void qotrt_xfree(void* p, size_t n);


struct QEnv
{
    int32_t n;
    QEnv *parent;   // 词法父帧的激活环境（链上溯由 cgen 静态定层）
    V16 a[1];       // 柔性尾部（实际 n 项）
};

extern QEnv *qotrt_env_new(int32_t n, QEnv *parent);


// QOTNative：函数内 static 提升为文件作用域（qotrt_lib.cpp 的
// #define static extern "C" 宏翻转要求 static 只出现在文件作用域；
// 单线程语义不变 —— 缓存/单例用途与函数内 static 等价）。
static QEnv *qotrt_env_link0_cp = nullptr; // 上一父环境
static QEnv *qotrt_env_link0_cl = nullptr; // 其链节
extern QEnv *qotrt_env_link0(QEnv *parent);

// 读/写捕获槽的唯一入口：返回槽指针（cgen 以 (*qotrt_env_at(env,i)) 形式
// 内联到读写表达式里；env 空或越界返回兜底槽而非 UB —— 上游编译器保证
// 不发生，这里防御的是手写/反序列化产物）。
static V16 qotrt_env_at_none_cell; // QOTNative：同上提升（VT_NONE 兜底槽单例）
extern V16 *qotrt_env_at(QEnv *e, int32_t i);

// 上溯 k 层词法父环境（cgen 的 level≥1 upval 用；k 超链返回最外层）
extern QEnv *qotrt_env_up(QEnv *e, int32_t k);

// 【PROMAX-U1】upval 寻址的内联快路径（发射点用）。判据与 env_up/env_at
// 逐字一致；热判据（链非空、常量合法下标）不调函数，慢形态回落原函数。
// cgen 的每次 upval 读写从「env_up 调用 + env_at 调用」缩为一条寻址，
// 且 gcc 内联后同级链自动 CSE（b8a 的 step 体内 4 次寻址共享一次 parent walk）。
extern QEnv *qotrt_env_up2(QEnv *e, int32_t k);
extern V16 *qotrt_env_at2(QEnv *e, int32_t i);

// env 值槽（VT_ENV）→ 裸指针；未分配（VT_NONE 等）→ nullptr
extern QEnv *qotrt_env_of(V16 v);

extern V16 qotrt_env_v(QEnv *e);

// ---- 闭包值：函数入口表下标 + 环境 ----
struct QClosure
{
    int32_t fn;   // cgen 生成的 qot_clo_fns[] 下标
    QEnv *env;
};

typedef void (*QotCloFn)(V16 *ret, V16 *args, int argc, int depth, QEnv *env);

extern V16 qotrt_closure_new(int32_t fn, QEnv *env);

// ---- 错误对象元语（F2 第一步：err()/is_err()/err_val()）----
struct QErr
{
    V16 payload;
};

extern V16 qotrt_err_make(V16 payload);

extern bool qotrt_is_err(V16 v);

extern V16 qotrt_err_payload(V16 v);

// ---- 最小对象模型：QObj + 类型表 ----
struct QObj
{
    int32_t tid;   // qotrt_types 下标
    V16 a[1];      // 柔性尾部：实际 nfields 项（声明序偏移）
};

struct QTypeDesc
{
    const char *name;      // 类名（tostring 用：<Name>）
    int32_t nfields;       // 字段数（= 声明序偏移上界）
    const int32_t *foff;   // [全局 fid] → 字段偏移（-1 = 无）
    const QotCloFn *mfns;  // [全局 mid] → 方法函数指针（0 = 无）
};

// cgen 主 TU 单点定义（无类的程序发射空表 + 0，FIELD op 恒得 null ——
// 无类程序不会发射 FIELD op，这是防御性兜底而非可达路径）。与
// qot_clo_fns/qotrt_clo_count 同一模式：头内 extern 声明、cgen 非 static
// 定义（C++ 链接，两侧同 mangling）。
extern QTypeDesc qotrt_types[];
extern int qotrt_ntypes;

extern V16 qotrt_obj_v(QObj *o);

extern V16 qotrt_obj_new(V16 *args, int argc);

extern int32_t qotrt_obj_field_off(const QObj *o, int fid);

extern V16 qotrt_obj_get(V16 obj, int fid);

extern void qotrt_obj_set(V16 obj, int fid, V16 value);

// ---- 异常着陆栈（try/catch 的运行时半边；另一半在 cgen 的 setjmp 发射）----
// 契约：
//   * 正常路径零开销 —— 无 try 的程序不触碰这里的任何全局；
//   * throw 经最近的着陆点 longjmp；被抛值放 qotrt_thrown（跨 longjmp 存活）；
//   * 未捕获 = 确定性致命：stderr [2001] + exit 4（错误码/退出码见 qot_error_contract.h）；
//   * 深度/超时上限不可被 catch（它们是资源契约，不是用户错误）；
//   * throw 放弃的堆对象按 arena-free 定价由池持有（README 21.4 记账），
//     不做回收 —— 修复它的 scope-arena 登记（路线图 F3 坑点）等 GC 决策一起动。

// 【PROMAX-E1】自制 x64 局部跳转原语（qot_sjmp/qot_ljmp）。
// 为什么：MinGW-w64 的 longjmp 走 SEH/展开路径，本机实测 ~1500ns/次 ——
// b5b 的 throw/catch 单价 1628ns 里 94% 是它。原语只保存/恢复 RIP/RSP 与
// callee-saved（RBP/RBX/R12-R15），单次 ~15ns：
//   * qot_sjmp 挂 __attribute__((returns_twice))：编译器把它当 setjmp
//     对待 —— 返回后强制重载寄存器缓存值，跨恢复的正确性与正规
//     setjmp/longjmp 完全同律（这正是 returns_twice 属性存在的意义）；
//   * 恢复集合 = x64 调用约定的 callee-saved 集合 + 栈 + 返回地址：
//     qot_ljmp 之后执行流精确回到「qot_sjmp 调用点之后」且寄存器态与
//     「刚从 qot_sjmp 正常返回」一致（除返回值为 1 而非 0）；
//   * 与正规 longjmp 的差别仅在于不做 SEH 展开登记 —— 本运行时的着陆点
//     全部是 POD（无 C++ 析构语义可跳过），展开是纯开销；
//   * MSVC / 非 x64 / QOT_NO_FAST_SJ=1：回落正规 setjmp/longjmp。
#if defined(__GNUC__) && defined(__x86_64__) && !defined(QOT_NO_FAST_SJ)
#define QOT_FAST_SJ 1
struct QrtJmpBuf
{
    void *rip, *rsp, *rbp, *rbx, *r12, *r13, *r14, *r15;
};
// 【R0-O0】optimize("O2")：dev 档全 TU 走 -O0 时，这两函数仍按 O2 编——
// -O0 强制帧指针（RBP 为帧基），与 asm 内改写 RSP/RBP 的恢复语义冲突
// （实测 "bp cannot be used in 'asm' here"）；函数级钉死优化级后 -O0 可用。
extern __attribute__((returns_twice, noinline, optimize("O2"))) int qot_sjmp(QrtJmpBuf *j);
extern __attribute__((noreturn, noinline, optimize("O2"))) void qot_ljmp(QrtJmpBuf *j, int v);
struct QotrtLanding
{
    QrtJmpBuf jb;
    QotrtLanding *prev;
};
#define QOT_SJ_SET(l) qot_sjmp(&(l)->jb)
#define QOT_SJ_JMP(l) qot_ljmp(&(l)->jb, 1)
#else
struct QotrtLanding
{
    jmp_buf jb;
    QotrtLanding *prev;
};
#define QOT_SJ_SET(l) setjmp((l)->jb)
#define QOT_SJ_JMP(l) longjmp((l)->jb, 1)
#endif

#ifdef QOT_RT_SPLIT
extern QotrtLanding *qotrt_landings;
#else
static QotrtLanding *qotrt_landings = nullptr;
#endif
#ifdef QOT_RT_SPLIT
extern V16 qotrt_thrown;
#else
static V16 qotrt_thrown;
#endif

extern void qotrt_fail_not_callable(uint8_t t);

// qotrt_throw 定义在 qotrt_to_str_value 之后（未捕获文案要字符串化被抛值）


// ---- 循环 arena 回收（M-PERF 收尾二，b3a 形态）----
// lir_opt.arena_loops 对「逃逸判定通过」的循环在头/回边插桩本对函数：
// push 快照 bump 指针，pop 回滚 —— 本轮切出的 slab 块被下一轮原地覆盖，
// 分配回归 O(1) 且无进货（RSS 平坦）。安全性由两级保证：
//   * 编译期：逃逸否决 —— 循环内分配的槽若在出口后被使用（或流向跨轮
//     容器/未内联调用），整个循环不插桩（pass 保守判定；P0-POOL-1 后
//     含容器内容逃逸否决与幻影循环否决，见 lir_opt.arena_loops 契约）；
//   * 运行期：arena 区间内 xfree 丢弃不进 free_list（见 xfree 注释），
//     free_list 借块地址与 bump 无关、pop 后依然有效；跨 slab 进货的新
//     slab 被 pop 遗忘 —— 与 arena-free 账面一致。
// 嵌套循环用栈配对（深度 8；pass 只对无函数调用边界的循环插桩，实际深度 1~2）。
extern void qotrt_arena_push(void);

extern void qotrt_arena_pop(void);

extern char *qotrt_strdup(const char *s, int32_t len);

extern QStr *qotrt_str_new(const char *s, int32_t len);

// 1 字符串驻留：len==1 直接返回静态驻留对象（零分配，见 qotrt_char_intern
// 注释）。b1d（1e7 次取字符）从「每次 1~2 次堆分配」降到「一次数组取址」。
// 语义前提与旧缓存一致：字符串不可变 + shared=1 挡住原地追加 → 多槽共享
// 同一个驻留对象在语言层不可观测（四方差分与 --suite 守卫）。

extern V16 qotrt_str(const char *s, int32_t len);

// 常量池/借用视图：shared=1，hash 可外部预填（dict_keys 零拷贝键用槽内哈希）
extern V16 qotrt_str_shared(const char *s, int32_t len, uint64_t hash_hint);

extern V16 qotrt_arr_new(int32_t cap_hint);

// QArr 的元素缓冲是独占所有权（qotrt 之外无人持有其地址 —— cgen 全部经
// (QArr*)a->a 访问），扩容旧块可安全入池复用。
extern void qotrt_arr_push(QArr *a, V16 v);

// ---------------------------------------------------------------- 字符串哈希/字典
extern uint64_t qotrt_hash(const char *s, size_t n);

static const uint64_t QD_EMPTY = 0;
static const uint64_t QD_DELETED = 1;

// 键写入：≤8B 内联（拷贝进槽，含于槽的 cache line），>8B 外部借用。
extern void qotrt_slot_setkey(QDictSlot *at, const char *k, int32_t klen);

// 键比较：at/find 共用（放置与查找同判据，正确性）。先比键长再 memcmp，
// 与既有序列语义一致。**内容比较是最终判据** —— 槽里的 h 只是预筛，32 位
// 标签相同时也必须 memcmp 才算命中（E1 的安全边界，见 QDictSlot 注释）。
extern bool qotrt_slot_keyeq(const QDictSlot *sl, const char *k, int32_t klen);

extern V16 qotrt_dict_new();

// 双哈希步进（M-PERF 收尾）：步长取哈希高位、恒为奇数。cap 是 2 的幂 →
// 奇步长与 cap 互素，探测序列仍保证遍历全表（完整性与线性探测等价），但
// 相邻哈希不再共享同一条探查路径 —— 线性探测的主聚类消失，负载因子 α 下
// 期望探测数回到 O(1/(1-α))，0.625 下 ~2.7 槽 vs 线性 ~8.5 槽。
// at / find / grow 三处必须共用本函数：插入放置与查找走的是**同一条**
// 序列，任何一处单独改步进都会让已插入的键找不到（正确性，非性能）。
extern int32_t qotrt_probe_step(uint64_t h, int32_t mask);

extern void qotrt_dict_grow(QDict *d, int32_t ncap);

// 插入路径的键处理从 strdup 改为【借用】（M-PERF）：
//   * 键缓冲来自 QStr（qotrt_str* 家族）或 qbuf —— 按文件头不变式，
//     这些缓冲永不释放、永不再写入（增长=换新缓冲+重指）；
//   * 借用视角因此永恒有效：被追加的原串会拿到新缓冲，旧缓冲字节不变，
//     字典里已入槽的键保持原值 —— 与 strdup 复制语义逐字节可观察等价；
//   * 每键省一次堆分配 + 全量拷贝（b2b/b7a 的插入路径大头之一）。
extern V16 *qotrt_dict_at(QDict *d, const char *k, int32_t klen, uint64_t h);

extern V16 *qotrt_dict_find(QDict *d, const char *k, int32_t klen, uint64_t h);

extern uint64_t qotrt_vhash(V16 *v);

// 【PROMAX-D2】find 的首槽特化（发射点内联展开用）。
// 判据与 qotrt_dict_find 逐字一致（同 h → 同 i 起点）：只比较首槽。
//   * 首槽 tag 命中且 keyeq → 值槽指针（负载 0.625 下 ~62% 的查找走这条）；
//   * 否则返回 nullptr —— 调用方回落完整 qotrt_dict_find 重探（首槽重比一次
//     ~2ns，只在 miss 分支付）。
// 与直接给 find 挂 always_inline 的取舍：内联整 find 是 ~40 指令 × 全部调用点
// （icache 与编译体积代价），首槽特化是 ~12 指令且 miss 分支冷。
extern V16 *qotrt_dict_find1(QDict *d, const char *k, int32_t klen, uint64_t h);

// ---------------------------------------------------------------- 字符串化（逐字节对齐 VM）
// 整数 → 十进制（手工拼位，~10ns；snprintf 同任务 ~150ns）。
// 仅用于「结果可证明与 snprintf 逐字节一致」的两条路径：
//   * concat 的整数分支：原实现就是 %lld，手工输出与它逐字节一致（含 INT64_MIN）；
//   * %f 的整数值特化：|v| < 9e15 < 2^53 时 double 精确表示该整数，UCRT 的 %f
//     输出 = 整数部分逐位 + ".000000"，手工拼位一致。非整数值/超界一律回 snprintf。
extern std::size_t qotrt_fmt_i64(char *dst, int64_t v);

// 路径一（Value::toString / output / strings()）：NUMBER 一律 %f（6 位小数）。
// -0.0 不进整数特化（%f 会保负号，特化会丢 —— VM/AOT 输出一致性由套件守卫）。
extern std::size_t qotrt_num_to_buf(double num, char *buf, size_t cap);

// 路径二（+ 拼接 lambda）：整数值 → int64 十进制；否则 %f
extern std::size_t qotrt_num_to_buf_concat(double num, char *buf, size_t cap);

struct QBuf
{
    char *p;
    size_t len;
    size_t cap;
};

extern void qbuf_need(QBuf *b, size_t n);

// 前置声明（ipappend/采纳路径用；实现在下方原位）
static void qbuf_append(QBuf *b, const char *s, size_t n);
static void qbuf_num_concat(QBuf *b, double num);
static void qbuf_int_concat(QBuf *b, long long i); // 【S3】
static void qotrt_tostring(V16 *v, QBuf *b);

// QBuf → QStr 的零拷贝采纳：缓冲所有权直接移交（免一次全量 strdup+拷贝）。
// 采纳后的缓冲遵守字符串缓冲不变式（永不释放/永不再写入）。
extern V16 qotrt_str_from_qbuf(QBuf *b);

// ---------------------------------------------------------------- str+str 直拼（M-PERF）
// 两侧都是串时绕开 QBuf 通用路径（tostring 分派 + 增长式缓冲 + 再拷贝），
// 直接精确分配一次、两段 memcpy。语义与 qotrt_arith op1 的串+串分支逐字节一致。
extern V16 qotrt_strcat_ss(QStr *a, QStr *b);

// ---------------------------------------------------------------- 独占追加（M-PERF 核心）
// `s = s + rhs` 的原地追加快路径。仅供 lir_cgen.py 的【追加资格分析】发射
// （QOT_NO_APPEND=1 关闭）—— 静态证明「该槽当前值由本槽自拼接产生且从未
// 泄漏给其它槽/容器/调用」，shared 位是运行期第二道闸。
// 语义与 qotrt_arith(1, acc, rhs) 逐字节一致，差异只在缓冲策略：
//   * acc 为私有串 → 增长 = 新缓冲 + 迁移 + 重指（旧缓冲不释放 —— Arena-free，
//     别名视角永远看到旧字节，等价于全量拷贝语义对世界的可观察效果）；
//   * 其余情形（acc 非串 / shared / 越界）→ 全量拷贝出全新私有串。
// 结果写回 *acc 本体（同一 V16 槽，无新临时）。
extern void qotrt_str_ipappend(V16 *acc, V16 *rhs);

extern void qbuf_append(QBuf *b, const char *s, size_t n);

extern void qbuf_num(QBuf *b, double num);

extern void qbuf_num_concat(QBuf *b, double num);

// 【S3】整数的两种文本形态（tostring 与 "+" 拼接）：一律十进制、无小数点。
// 与 double 的两个格式函数（%f / concat 专用）互不干扰。
extern void qbuf_int(QBuf *b, long long i);

extern void qbuf_int_concat(QBuf *b, long long i);

// Value::toString 的复刻（vm_types.h:749）：数组/字典是【字面】"[...]"/"{...}"，
// number 走 std::to_string（%f），NONE→"<none>"。strings() 与 + 拼接用这一份。
extern void qotrt_tostring(V16 *v, QBuf *b);

// valueToString 的复刻（builtin.cpp:934）：数组 [..] 字典 {k: v, ..} 递归（仅 output 用）
extern void qotrt_to_str_value(V16 *v, QBuf *b);

// ---- throw（未捕获文案需要 to_str_value，故置于此）----
extern void qotrt_throw(V16 v);

// ---- err()/is_err()/err_val() 的内置入口（args/argc 签名，进 builtins.toml）----
extern V16 qotrt_err(V16 *args, int argc);

extern V16 qotrt_bi_is_err(V16 *args, int argc);

extern V16 qotrt_err_val(V16 *args, int argc);

extern const char *qotrt_truthy_str(V16 *v);

// ---------------------------------------------------------------- 算术（复刻 vm_executor case 10）
// op: 1..14 与字节码 BINARY_OP 子码一致
//
// f64 快速路径（T-44）：语义与上面一致，输入已是裸 double。
// 定义在 qotrt_arith 之前（case 4/5 委托到这里，单一实现 G-11）。

extern double qotrt_fdiv(double a, double b);

// qotrt_fmod_ —— % 运算的唯一实现（qotrt_arith case 5 与 LIR MOD_F 都走这里）。
//
// 精确整数快路径（N-02 后续：% 是 order_engine 热循环的剩余大头）：
// 当 a、b 都是 [-2^31+1, 2^31-1] 内的整数值时，数学余数 r = a - b*trunc(a/b)
// 满足 |r| < |b| <= 2^31-1，本身是 int32 域内的整数，因此 double 必能精确表示；
// 而 C 的 % 与 fmod 同为「向零截断」语义、余数符号都随被除数，
// 故 (double)(ia % ib) 与 std::fmod(a, b) 逐位相等（G-10：不是近似替换，是精确改写）。
// 两个特意的保守边界：
//   * 下界取 -2^31+1 而非 INT_MIN：ia=INT_MIN, ib=-1 时 32 位 idiv 的商会溢出，
//     触发 #DE 硬件异常（进程崩溃）。排除后任意组合 |q| <= 2^31-1 不可能溢出；
//     落在界外的输入原样走 std::fmod（精确，只是慢）。
//   * 零余数按被除数符号位回填 -0.0：fmod(-5, 5) = -0.0 而 0 % 5 = +0，
//     VM 的 %f 输出会把两者打成 "-0.000000" / "0.000000"——可观察，必须保号。
//     （判据用 std::signbit 而不是 a < 0：-0.0 < 0.0 在 IEEE 下为假。）
// b == 0 仍按 VM 定价行为返回 0（fmod 本身是 NaN，这里对齐 case 5 的 b!=0 判式）。
extern double qotrt_fmod_(double a, double b);

// 常量除数特化：cgen 对「MOD_F 且除数是编译期已知的非零小整数」发射本入口。
// 除数已知后免掉一半的范围检查与一次 int 转换，且 MSVC /O2 会把 `% c`
// （常量）强度削减成乘法+移位序列，完全绕开 div 硬件指令。
// 精确性论证与 qotrt_fmod_ 相同；c==0 / 超界 / 非整数输入委托回通用路径。
extern double qotrt_fmod_ci(double a, int c);

extern void qotrt_arith(int op, V16 *l, V16 *r, V16 *out);

extern void qotrt_unary(int op, V16 *a, V16 *out);

// ---------------------------------------------------------------- 下标（复刻 case 42/43）
extern void qotrt_index_get(V16 *c, V16 *idx, V16 *out);

extern void qotrt_index_set(V16 *c, V16 *idx, V16 *val);

// ---------------------------------------------------------------- 内置函数（复刻 builtin.cpp，支持集内的）
extern void qotrt_output(V16 *args, int argc);

extern V16 qotrt_input(V16 *args, int argc);

extern V16 qotrt_push(V16 *args, int argc);

extern V16 qotrt_glen(V16 *args, int argc);

extern V16 qotrt_dict_set(V16 *args, int argc);

extern V16 qotrt_dict_get(V16 *args, int argc);

extern V16 qotrt_dict_keys(V16 *args, int argc);

extern V16 qotrt_type(V16 *args, int argc);

extern V16 qotrt_gtypes(V16 *args, int argc);

extern V16 qotrt_strings(V16 *args, int argc);

extern V16 qotrt_numbers(V16 *args, int argc);

extern V16 qotrt_is_number(V16 *args, int argc);

extern V16 qotrt_iter_len(V16 *args, int argc);

// 【M3 0】for-in 脱糖内部元语：dict → 键数组物化（槽序，与
// dict_keys 同一实现），其余类型原样透传。`for (k in d)` 由此从「静默
// 零次」（iter_len(dict)==0 的历史行为保持不动）变为按槽序迭代键 ——
// 与官方姿势 `for (k in dict_keys(d))` 同源同价。每条 for 语句入口调用
// 一次（非每迭代），分配代价 = 一次键数组物化。
extern V16 qotrt_for_keys(V16 *args, int argc);

// ---------------------------------------------------------------- 单参核心入口（N-05 内置快速通道）
// cgen 对 argc 匹配的 CALL_BUILTIN 直接发核心入口，免掉调用点的 V16 args[]
// 数组构建（每参一次 16B 拷贝）。核心入口一律委托上面的 argc 版本——语义
// 只有一份实现（G-11：两处手写同一语义迟早漂移）。cl /O2 会把它们整体内联，
// args 指针退化为调用点槽的直接引用，等效于把函数体展开进调用点。
extern V16 qotrt_iter_len1(V16 *a);
extern V16 qotrt_is_number1(V16 *a);
extern V16 qotrt_glen1(V16 *a);
extern V16 qotrt_type1(V16 *a);
extern V16 qotrt_gtypes1(V16 *a);
extern V16 qotrt_strings1(V16 *a);
extern V16 qotrt_numbers1(V16 *a);

extern V16 qotrt_push2(V16 *arr, V16 *v);

extern void qotrt_output1(V16 *a);

// ---------------------------------------------------------------- 常量池
// 由 cgen 生成的初始化器填 consts[]（字符串在运行期建堆对象）
#ifdef QOT_RT_SPLIT
extern V16 *qotrt_consts;
#else
static V16 *qotrt_consts = nullptr;
#endif
#ifdef QOT_RT_SPLIT
extern int qotrt_nconsts;
#else
static int qotrt_nconsts = 0;
#endif

extern V16 qotrt_const(int idx);

// ---------------------------------------------------------------- 资源上限（S-03）
// QOT_TIMEOUT_MS：回跳计数预算（main() 里读环境变量，0/未设 = 不限）。
// 每次循环回边（JMP/BR 目标 ≤ 当前 pc）计数一次；超限 → stderr [2000] + exit 5（超时档）。
// 粒度是粗校准（TICKS_PER_MS 为经验常数），目的是兜底死循环而非精确计时。
#ifdef QOT_RT_SPLIT
extern long long qotrt_ticks;
#else
static long long qotrt_ticks = 0;
#endif
#ifdef QOT_RT_SPLIT
extern long long qotrt_tick_limit;
#else
static long long qotrt_tick_limit = -1;   // -1 = 未初始化；INT64_MAX = 不限
#endif
#ifdef QOT_RT_SPLIT
extern int qotrt_max_depth;
#else
static int qotrt_max_depth = QOT_DEFAULT_MAX_DEPTH; // 递归深度上限（QOT_MAX_DEPTH 可覆盖）
#endif

extern void qotrt_fail_timeout(long long ms);

extern void qotrt_fail_depth(int depth);

// 【可鉴符】静态原生域的 checked arithmetic：溢出即确定性错误，
// 不做动态域的「整数溢出提升浮点」。
extern void qotrt_fail_native_overflow(const char *op);

extern void qotrt_fail_native_divzero(const char *op);

// 【可鉴符】typed 整数 checked 算术（三档同一契约）。
// 裸档直接发射内联 __builtin_*_overflow；--safe 档与直译器走这里 ——
// 不这样做就会出现「同一份代码裸档崩、safe/直译器静默提升浮点」的分裂。
//   nt  ：1=i32 2=u32 3=i64 4=u64（NativeType 枚举值）
//   pred：1=+  2=-  3=*
// 操作数不是整数（静态域之外）时直接返回，交回动态语义。
extern void qotrt_native_checked_arith(int nt, int pred, V16 *a, V16 *b);

// 【可鉴符】typed 整数的除零判定（int_div / int_mod）。
// 动态域保持 -1 哨兵（旧约定）；typed 域必须确定性中止，三档一致。
extern void qotrt_native_checked_divzero(V16 *a, V16 *b, const char *op);

// 【可鉴符】显式转换边界：any -> typed（带运行时检查/明确截断语义）。
extern V16 qotrt_to_i64(V16 *a, int);
extern V16 qotrt_to_u64(V16 *a, int);
extern V16 qotrt_to_i32(V16 *a, int);
extern V16 qotrt_to_u32(V16 *a, int);
extern V16 qotrt_to_f64(V16 *a, int);
extern V16 qotrt_to_f32(V16 *a, int);
extern V16 qotrt_to_bool_v(V16 *a, int);
extern V16 qotrt_identity(V16 *a, int);

extern void qotrt_init_limits();

extern void qotrt_tick();

// ============================================================================
// P0.1 原语层（0 · CP-2 · docs/ §4.1–4.6）
// ----------------------------------------------------------------------------
// 规格 = P0.1 批：A 文件与路径 / B 字符串 / D 数字 / E 数组 / F 字典。
// 语义纪律（§4.0/§7，与 builtins.toml 的 desc 一一对应）：
//   * 失败哨兵不抛异常：数值 → -1；字符串 → ""；数组/字典 → null；布尔 → false；
//   * 成功哨兵不与失败混淆（str_find 未命中 -1；file_read 读空 ""）；
//   * 字符串 = UTF-8 字节序列：str_* 按字节，char_* 按 UTF-8 码点
//     （非法字节各按 1 个字符计，与解释器 oracle 的 surrogateescape 口径一致）；
//   * 文件一律**字节语义**（无文本模式换行翻译；§8 跨平台表）；
//   * 句柄 = 数字（1 起，0 无效；close 后永久失效，可被复用检测——槽存世代）；
//   * 数组越界读 null / 写忽略；字典键统一 tostring（数字键 "5.000000"）；
//   * 平台差异全部吸收在这一层：Windows 走 W 系 API（UTF-8↔UTF-16 边界
//     转换，中文/非 ANSI 路径安全），POSIX 走 dirent/stat/flock。
// 内存纪律（文件头不变式）：QStr/QArr/QDict 分配后永不释放；xfree 只用于
// 「独占临时缓冲」，且必须带原分配尺寸。
// ============================================================================

// ---- 高阶原语的闭包回调（arr_map/filter/reduce/sort_by）----
// 生成代码的入口表是 TU 定义（lir_cgen 去 static），这里 extern 引用。
// 深度守卫：原语回调不经过 cgen 的 depth 参数链，用独立计数对 qotrt_max_depth
// 兜底 —— 否则 fn 里递归 arr_map 会打穿 C 栈（硬崩溃，违宪法 6）。
typedef void (*QotCloFn)(V16 *ret, V16 *args, int argc, int depth, QEnv *env);
extern QotCloFn qot_clo_fns[];
extern int qotrt_clo_count;

#ifdef QOT_RT_SPLIT
extern int qotrt_cb_depth;
#else
static int qotrt_cb_depth = 0;
#endif

extern V16 qotrt_clo_call(V16 clov, V16 *args, int argc);

extern bool qotrt_is_clo(V16 v);

// ---- 实参归一助手（两侧 oracle 逐位对齐的公共口径）----

// 数值化：NUM/BOOL 原样（bool 真=1.0）；其余 tostring 后 strtod
// （空前缀/不可解析 → 0.0，与 qotrt_numbers 定价一致）。
extern double qotrt_prim_num(V16 *v);

// int64 化（向零截断）。超域/NaN → ok=false，调用方按各自失败哨兵返回。
extern int64_t qotrt_prim_i64(V16 *v, bool *ok);

// 字节串读取：VT_STR 借用其缓冲（永不失效，不变式）；其余 tostring 进
// 临时 qbuf。调用方用完必须 qotrt_prim_bytes_free。
struct QrtBytes
{
    const char *p;
    int32_t len;
    QBuf tmp; // tmp.p != 0 时拥有缓冲
};

extern void qotrt_prim_bytes(V16 *v, QrtBytes *out);

extern void qotrt_prim_bytes_free(QrtBytes *b);

// 值相等（arr_index_of/remove/unique/eq 用）。口径 = 语言 `==` 的值语义：
// STR 比字节；NUM/NUM 比数值；NUM/BOOL 混合按真值（op11 定价：2 == true）；
// null/none 互等；其余（容器/闭包/err）不参与值相等 → false。
extern bool qotrt_veq(V16 *a, V16 *b);

// ---- UTF-8 码点助手（char_* 组；非法字节 = 1 个字符，逐字节跳过）----

extern bool qrt_utf8_valid(const char *s, size_t len);

// 第 i 个码点的起始字节下标；越界返回 len+1 哨兵
extern size_t qrt_char_start(const char *s, size_t len, int64_t ci);

extern size_t qrt_char_count(const char *s, size_t len);

// ---- 文件句柄表（句柄 = 1 起的槽号；0 无效）----
// 槽内容 = {FILE*, 世代}。close 后槽进空闲链但世代 +1 → 旧句柄数字立即失效
// （杜绝「close 后旧句柄数字摸到新文件」的复用错配；R15 句柄约定）。
struct QrtFileSlot
{
    FILE *f;
    uint32_t gen;
    int32_t next_free;
};

#ifdef QOT_RT_SPLIT
extern QrtFileSlot *qotrt_ftab;
#else
static QrtFileSlot *qotrt_ftab = nullptr;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_ftab_cap;
#else
static int32_t qotrt_ftab_cap = 0;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_ftab_free;
#else
static int32_t qotrt_ftab_free = -1;
#endif

extern int32_t qotrt_file_put(FILE *f);

// 取活跃 FILE*；句柄无效/已关 → nullptr
extern FILE *qotrt_file_of(V16 *v);

extern bool qotrt_file_close_h(int32_t h);

// ---- 平台层（Windows: W 系 API + UTF-8 边界转换 / POSIX: 直用 UTF-8）----
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#include <direct.h>
#include <sys/stat.h>

// UTF-8 → UTF-16。分配尺寸经 out_wchars 精确回传（xfree 必须带原分配尺寸
// 的池纪律），释放用 qrt_u16_free。
extern wchar_t *qrt_u16(const char *s, int32_t len, int32_t *out_wchars);
extern void qrt_u16_free(wchar_t *w, int32_t wchars);
extern FILE *qrt_fopen(const char *path, int32_t plen, const char *mode);
extern int qrt_remove(const char *path, int32_t plen);
extern int qrt_rename(const char *a, int32_t al, const char *b, int32_t bl);
extern bool qrt_copy(const char *a, int32_t al, const char *b, int32_t bl);
extern bool qrt_mkdir1(const char *path, int32_t plen);
extern bool qrt_rmdir(const char *path, int32_t plen);
struct QrtStat
{
    int64_t size;
    int64_t mtime;
    bool is_dir;
    bool is_file;
    bool readonly;
    bool ok;
};
extern bool qrt_stat(const char *path, int32_t plen, QrtStat *out);
extern bool qrt_exists(const char *path, int32_t plen);
extern bool qrt_truncate(FILE *f, int64_t len);
extern void qrt_sync(FILE *f);
extern bool qrt_lock(FILE *f, const char *mode, int32_t mlen);
#else
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/file.h>   /* POSIX: flock / LOCK_SH|LOCK_EX|LOCK_UN（qrt_lock 用到） */
#include <cerrno>
extern FILE *qrt_fopen(const char *path, int32_t plen, const char *mode);
extern int qrt_remove(const char *path, int32_t plen);
extern int qrt_rename(const char *a, int32_t al, const char *b, int32_t bl);
extern bool qrt_copy(const char *a, int32_t al, const char *b, int32_t bl);
extern bool qrt_mkdir1(const char *path, int32_t plen);
extern bool qrt_rmdir(const char *path, int32_t plen);
struct QrtStat
{
    int64_t size;
    int64_t mtime;
    bool is_dir;
    bool is_file;
    bool readonly;
    bool ok;
};
extern bool qrt_stat(const char *path, int32_t plen, QrtStat *out);
extern bool qrt_exists(const char *path, int32_t plen);
extern bool qrt_truncate(FILE *f, int64_t len);
extern void qrt_sync(FILE *f);
extern bool qrt_lock(FILE *f, const char *mode, int32_t mlen);
#endif

// mode 串 → fopen 模式（一律字节语义）。非法 → nullptr。
extern const char *qrt_fmode(const char *m, int32_t len);

extern V16 qotrt_file_open(V16 *args, int argc);

extern V16 qotrt_file_close(V16 *args, int argc);

extern V16 qotrt_handle_valid(V16 *args, int argc);

extern V16 qotrt_file_read(V16 *args, int argc);

extern V16 qotrt_file_read_all(V16 *args, int argc);

extern V16 qotrt_file_write(V16 *args, int argc);

static int qrt_fseek_off(FILE *f, int64_t off, int whence); // 定义在 seek 原语旁
static int64_t qrt_ftell_off(FILE *f);

extern V16 qotrt_file_write_at(V16 *args, int argc);

extern int qrt_fseek_off(FILE *f, int64_t off, int whence);

extern int64_t qrt_ftell_off(FILE *f);

extern V16 qotrt_file_seek(V16 *args, int argc);

extern V16 qotrt_file_tell(V16 *args, int argc);

extern V16 qotrt_file_size(V16 *args, int argc);

extern V16 qotrt_file_flush(V16 *args, int argc);

extern V16 qotrt_file_truncate(V16 *args, int argc);

extern V16 qotrt_file_stat(V16 *args, int argc);

extern V16 qotrt_file_exists(V16 *args, int argc);

extern V16 qotrt_file_remove(V16 *args, int argc);

extern V16 qotrt_file_rename(V16 *args, int argc);

extern V16 qotrt_file_copy(V16 *args, int argc);

extern V16 qotrt_file_mtime(V16 *args, int argc);

extern V16 qotrt_file_lock(V16 *args, int argc);

extern V16 qotrt_file_sync(V16 *args, int argc);

// ---- P0-A 路径原语（纯字节算法；分隔符 / 与 \ 都收，输出统一 /）----

extern bool qrt_is_sep(char c);

// 规范化：分隔符统一 /，折叠重复，解析 . / ..（词法级，不碰文件系统）。
// 保留盘符（C:/）与开头的 /；.. 超出根时保留（语义：不假装能越过根）。
extern V16 qotrt_path_normalize_impl(const char *s, size_t len);

extern V16 qotrt_path_join(V16 *args, int argc);

// 尾部分隔符剥离（basename/dirname 共用；根 "/" 剥完为空）
extern size_t qrt_path_trim_tail(const char *s, size_t len);

extern V16 qotrt_path_basename(V16 *args, int argc);

extern V16 qotrt_path_dirname(V16 *args, int argc);

extern V16 qotrt_path_ext(V16 *args, int argc);

extern V16 qotrt_path_stem(V16 *args, int argc);

extern V16 qotrt_path_normalize(V16 *args, int argc);

extern V16 qotrt_path_is_absolute(V16 *args, int argc);

extern V16 qotrt_path_is_dir(V16 *args, int argc);

extern V16 qotrt_path_is_file(V16 *args, int argc);

// ---- 目录枚举（结果按字节序排序 = 跨平台确定序；不含 . 与 ..）----

extern bool qrt_names_sort_swap(const char *a, size_t al, const char *b, size_t bl);

extern V16 qotrt_dir_list(V16 *args, int argc);

extern V16 qotrt_dir_mkdir(V16 *args, int argc);

extern V16 qotrt_dir_mkdirs(V16 *args, int argc);

extern V16 qotrt_dir_remove(V16 *args, int argc);

extern int64_t qrt_dir_size_walk(const char *path, int32_t plen);

extern V16 qotrt_dir_size(V16 *args, int argc);

// ============================================================
// P0-B 字符串原语（字节级 + UTF-8 码点级）
// ============================================================

extern V16 qrt_str_v(QStr *q);

extern V16 qotrt_str_len(V16 *args, int argc);

extern V16 qotrt_str_empty(V16 *args, int argc);

extern V16 qotrt_str_slice(V16 *args, int argc);

extern V16 qotrt_str_byte_at(V16 *args, int argc);

extern int32_t qrt_find_bytes(const char *hay, size_t hl, const char *nd, size_t nl, size_t from);

extern V16 qotrt_str_find(V16 *args, int argc);

extern V16 qotrt_str_rfind(V16 *args, int argc);

extern V16 qotrt_str_contains(V16 *args, int argc);

extern V16 qotrt_str_starts_with(V16 *args, int argc);

extern V16 qotrt_str_ends_with(V16 *args, int argc);

extern V16 qotrt_str_count(V16 *args, int argc);

extern V16 qotrt_str_split(V16 *args, int argc);

extern V16 qotrt_str_split_lines(V16 *args, int argc);

extern V16 qotrt_str_split_n(V16 *args, int argc);

extern V16 qotrt_str_join(V16 *args, int argc);

// nmax：-1 = 全部；>0 = 限次。3 参形态（replace）与 4 参形态（replace_n）共用。
extern V16 qotrt_str_replace_impl(V16 *args, int argc, int64_t nmax);

extern V16 qotrt_str_replace(V16 *args, int argc);

extern V16 qotrt_str_replace_n(V16 *args, int argc);

extern V16 qotrt_str_case_impl(V16 *args, int argc, bool upper);

extern V16 qotrt_str_upper(V16 *args, int argc);

extern V16 qotrt_str_lower(V16 *args, int argc);

extern bool qrt_is_ws(char c);

extern V16 qotrt_str_trim(V16 *args, int argc);

extern V16 qotrt_str_ltrim(V16 *args, int argc);

extern V16 qotrt_str_rtrim(V16 *args, int argc);

extern V16 qotrt_str_pad_impl(V16 *args, int argc, bool left);

extern V16 qotrt_str_pad_left(V16 *args, int argc);

extern V16 qotrt_str_pad_right(V16 *args, int argc);

extern V16 qotrt_str_repeat(V16 *args, int argc);

extern V16 qotrt_str_reverse(V16 *args, int argc);

extern V16 qotrt_str_cmp(V16 *args, int argc);

extern V16 qotrt_str_eq_ignore_case(V16 *args, int argc);

extern V16 qotrt_str_index_of_any(V16 *args, int argc);

extern V16 qotrt_str_starts_with_any(V16 *args, int argc);

extern V16 qotrt_str_format(V16 *args, int argc);

// ---- char_*（UTF-8 码点级；非法字节 = 1 字符口径）----

extern V16 qotrt_char_len(V16 *args, int argc);

extern V16 qotrt_char_slice(V16 *args, int argc);

extern V16 qotrt_char_at(V16 *args, int argc);

extern V16 qotrt_char_index_byte(V16 *args, int argc);

extern V16 qotrt_char_upper(V16 *args, int argc);

extern V16 qotrt_char_lower(V16 *args, int argc);

extern V16 qotrt_str_utf8_valid(V16 *args, int argc);

extern V16 qotrt_str_hash(V16 *args, int argc);

// ============================================================
// P0-D 数字原语
// ============================================================

extern V16 qotrt_num_to_str(V16 *args, int argc);

extern V16 qotrt_num_to_str_int(V16 *args, int argc);

// 前后 ASCII 空白裁剪 + strtod 全串消耗（str_to_num/num_is_valid 同一口径）
extern double qrt_parse_num(const char *s, int32_t len, bool *ok);

// 【整数形态保留】纯整数字面量（可含 +/-，无小数点与指数）且在 i64 域内
// → VT_INT，打印为 "1" 而非 "1.000000"；其余仍 VT_NUM。失败哨兵保持 -1.0。
extern bool qrt_is_plain_int(const char *p, int32_t n);

extern V16 qotrt_str_to_num(V16 *args, int argc);

extern V16 qotrt_num_is_valid(V16 *args, int argc);

extern V16 qotrt_int_to_str(V16 *args, int argc);

extern V16 qotrt_str_to_int(V16 *args, int argc);

extern V16 qotrt_int_div(V16 *args, int argc);

// ---- P0-D 补：位运算（int64 域，失败哨兵 -1 与 int_div 同族定价）----
// 口径（与解释器镜像逐字同步，builtins.toml desc 同文）：
//   * 参数 = qotrt_prim_i64 严格整数化；非整 → -1；
//   * bit_shl 用 **uint64 承载**：有符号左移在 C 是 UB（1<<63），uint64
//     截断移位是定义行为；bit_shr = 算术右移（gcc/MSVC 的有符号 >> 均为
//     算术移位，C++20 起为标准保证）；移位数 s ∈ [0,63]，越域 → -1
//     （拒绝而非钳制——可预测优先于宽容）。
extern V16 qotrt_bit_and(V16 *args, int argc);

extern V16 qotrt_bit_or(V16 *args, int argc);

extern V16 qotrt_bit_xor(V16 *args, int argc);

extern V16 qotrt_bit_not(V16 *args, int argc);

extern V16 qotrt_bit_shl(V16 *args, int argc);

extern V16 qotrt_bit_shr(V16 *args, int argc);

extern V16 qotrt_int_mod(V16 *args, int argc);

extern V16 qotrt_int_floor_div(V16 *args, int argc);

extern V16 qotrt_num_abs(V16 *args, int argc);

extern V16 qotrt_num_sign(V16 *args, int argc);

extern V16 qotrt_num_min(V16 *args, int argc);

extern V16 qotrt_num_max(V16 *args, int argc);

extern V16 qotrt_num_clamp(V16 *args, int argc);

extern V16 qotrt_num_floor(V16 *args, int argc);

extern V16 qotrt_num_ceil(V16 *args, int argc);

extern V16 qotrt_num_round(V16 *args, int argc);

extern V16 qotrt_num_trunc(V16 *args, int argc);

extern V16 qotrt_num_is_nan(V16 *args, int argc);

extern V16 qotrt_num_is_inf(V16 *args, int argc);

extern V16 qotrt_num_eq(V16 *args, int argc);

extern V16 qotrt_exp(V16 *args, int argc);

extern V16 qotrt_log(V16 *args, int argc);

extern V16 qotrt_log2(V16 *args, int argc);

extern V16 qotrt_log10(V16 *args, int argc);

extern V16 qotrt_sin(V16 *args, int argc);

extern V16 qotrt_cos(V16 *args, int argc);

extern V16 qotrt_tan(V16 *args, int argc);

extern V16 qotrt_asin(V16 *args, int argc);

extern V16 qotrt_acos(V16 *args, int argc);

extern V16 qotrt_atan(V16 *args, int argc);

extern V16 qotrt_atan2(V16 *args, int argc);

extern V16 qotrt_hypot(V16 *args, int argc);

// splitmix64：两侧同式的确定性伪随机（§8：rand 种子固定可复现）
#ifdef QOT_RT_SPLIT
extern uint64_t qotrt_rand_state;
#else
static uint64_t qotrt_rand_state = 0x853C49E6748FEA9BULL;
#endif

extern uint64_t qotrt_splitmix64(uint64_t *st);

extern V16 qotrt_rand_seed(V16 *args, int argc);

extern V16 qotrt_rand_int(V16 *args, int argc);

extern V16 qotrt_rand_range(V16 *args, int argc);

extern V16 qotrt_num_pi(V16 *args, int argc);

extern V16 qotrt_num_e(V16 *args, int argc);

// ============================================================
// P0-E 数组原语（含高阶回调）
// ============================================================

extern QArr *qotrt_arr_of(V16 *v);

extern V16 qotrt_bi_arr_new(V16 *args, int argc);

extern V16 qotrt_arr_new_n(V16 *args, int argc);

extern V16 qotrt_arr_from(V16 *args, int argc);

extern V16 qotrt_arr_len(V16 *args, int argc);

extern V16 qotrt_arr_get(V16 *args, int argc);

extern V16 qotrt_arr_set(V16 *args, int argc);

extern V16 qotrt_bi_arr_push(V16 *args, int argc);

extern V16 qotrt_arr_pop(V16 *args, int argc);

extern V16 qotrt_arr_insert(V16 *args, int argc);

extern V16 qotrt_arr_remove_at(V16 *args, int argc);

extern V16 qotrt_arr_remove(V16 *args, int argc);

extern V16 qotrt_arr_clear(V16 *args, int argc);

extern V16 qotrt_arr_index_of(V16 *args, int argc);

extern V16 qotrt_arr_contains(V16 *args, int argc);

extern V16 qotrt_arr_count(V16 *args, int argc);

extern V16 qotrt_arr_slice(V16 *args, int argc);

extern V16 qotrt_arr_concat(V16 *args, int argc);

extern V16 qotrt_arr_reverse(V16 *args, int argc);

// ---- 稳定排序（数字 < 字符串 < 其它；同 rank2 保持原相对序；并列稳定）----
extern int qrt_rank_of(const V16 *v);

extern bool qrt_val_less(const V16 *a, const V16 *b);

extern void qrt_msort_v16(V16 *a, V16 *tmp, int32_t lo, int32_t hi);

extern V16 qotrt_arr_sort(V16 *args, int argc);

struct QrtSortPair
{
    V16 key;
    int32_t idx;
};

extern void qrt_msort_pairs(QrtSortPair *a, QrtSortPair *tmp, int32_t lo, int32_t hi);

extern V16 qotrt_arr_sort_by(V16 *args, int argc);

extern V16 qotrt_arr_unique(V16 *args, int argc);

extern V16 qotrt_arr_flatten(V16 *args, int argc);

extern V16 qotrt_arr_map(V16 *args, int argc);

extern bool qrt_truthy_of(const V16 *v);

extern V16 qotrt_arr_filter(V16 *args, int argc);

extern V16 qotrt_arr_reduce(V16 *args, int argc);

extern double qrt_arr_num_fold(V16 *args, int argc, int mode);

extern V16 qotrt_arr_sum(V16 *args, int argc);

extern V16 qotrt_arr_min(V16 *args, int argc);

extern V16 qotrt_arr_max(V16 *args, int argc);

extern V16 qotrt_arr_join(V16 *args, int argc);

extern V16 qotrt_arr_copy(V16 *args, int argc);

extern V16 qotrt_arr_eq(V16 *args, int argc);

// ============================================================
// P0-F 字典原语（dict_get/set/keys 已有，见 builtin 节）
// ============================================================

extern QDict *qotrt_dict_of(V16 *v);

// 从槽里取键字节指针（内联键拷到栈缓冲；外部键借用——调用内不失效）
extern char *qrt_slot_key(QDictSlot *sl, char kbuf[9]);

extern V16 qotrt_bi_dict_new(V16 *args, int argc);

extern V16 qotrt_dict_from(V16 *args, int argc);

extern V16 qotrt_dict_len(V16 *args, int argc);

extern V16 qotrt_dict_get_or(V16 *args, int argc);

extern V16 qotrt_dict_has(V16 *args, int argc);

extern V16 qotrt_dict_del(V16 *args, int argc);

extern V16 qotrt_dict_values(V16 *args, int argc);

extern V16 qotrt_dict_items(V16 *args, int argc);

extern V16 qotrt_dict_clear(V16 *args, int argc);

extern V16 qotrt_dict_copy(V16 *args, int argc);

extern V16 qotrt_dict_merge(V16 *args, int argc);

extern V16 qotrt_dict_update(V16 *args, int argc);

extern V16 qotrt_dict_invert(V16 *args, int argc);

// 路径切分（"a.b.c" 按字节 '.'；空段跳过 —— "a..b" 同 "a.b"）
extern int32_t qrt_path_segs(const char *p, int32_t len, const char **segs, int32_t *seg_len, int32_t max_segs);

extern V16 qotrt_dict_get_path(V16 *args, int argc);

// ================================================================ JSON
// native 侧 JSON（0）：与解释器逐位对齐 —— 数字走 f64 规范形
// （整数值无小数；非整数值用最短往返，等价 Python repr）；字符串默认不做
// \uXXXX 转义（ensure_ascii=False，与解释器默认一致）。
extern void qotrt_json_num(QBuf *b, double d);

extern void qotrt_json_str(QBuf *b, const char *s, int32_t len, bool esc_ascii);

extern void qotrt_json_write(V16 v, QBuf *b, int indent, int depth, bool esc_ascii);

extern V16 qotrt_json_encode(V16 *args, int argc);

extern V16 qotrt_json_pretty(V16 *args, int argc);

// ---- 解码：递归下降；失败 → null（解释器侧抛错 —— 登记定价，见 GAPS） ----
struct QJsonP
{
    const char *s; int32_t n; int32_t i; bool ok;
};

extern void qjp_ws(QJsonP *p);

static V16 qjp_value(QJsonP *p, int depth);

extern void qjp_utf8(QBuf *b, unsigned int cp);

extern V16 qjp_string(QJsonP *p);

extern V16 qjp_value(QJsonP *p, int depth);

extern V16 qotrt_json_decode(V16 *args, int argc);

extern V16 qotrt_json_valid(V16 *args, int argc);

extern V16 qotrt_dict_set_path(V16 *args, int argc);

// ============================================================================
// P0.2 原语层（0 · docs/ §4.3 / §4.7 / §4.8 / §4.11）
// ----------------------------------------------------------------------------
// 规格 = P0.2 批：C 编码与字节(15) + G 时间与调度(11) + H 系统与进程(21) +
// K 类型与错误(11)，共 58 条。与 P0.1 同一套纪律：
//   * 失败哨兵不抛异常：数值 → -1；字符串 → ""；数组/字典/句柄 → null；布尔 → false；
//   * 两侧 oracle 逐位一致：本节每个可观察口径（UTF-8 扫描器、hex/base64 字母表、
//     env 排序、time_parse 子集、weekday/yday 约定）在 primitives.py 有逐行镜像；
//   * 句柄 = 数字（文件表 + 进程表共用判定；§4.0）；
//   * timer_after 明确缓议（需事件循环，§4.15 判例 9：调度策略进标准库）；
//     error_new/error_code 系按 §4.11 自注留给标准库期（宪法 7）。
// ============================================================================

#include <ctime>
#include <chrono>

#if !defined(_WIN32)
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <pwd.h>
#endif

// ---------------------------------------------------------------------------
// C 组 · UTF-8 严格扫描器（utf8_decode / utf8_char_count 的唯一口径）
// 规则（两侧镜像，逐字节确定）：
//   * 合法序列（RFC 3629 严格表）→ 解出码点；
//   * 其余每个非法前导字节产出 1 个 U+FFFD 并只前进 1 字节（后续字节各自
//     重新判定）—— "每非法字节一个替换符" 的朴素口径，不追 Unicode 的
//     maximal-subpart 建议（两边同式即可，确定性优先）。
// ---------------------------------------------------------------------------
extern bool qrt_u8_cont(unsigned char c);

// 返回 0 = 在 i 处解出 1 个码点（写入 cp）；否则 = 非法，消费 1 字节。
extern int32_t qrt_u8_step(const unsigned char *b, int32_t n, int32_t i, uint32_t *cp);

static const char QRT_REPL[3] = {static_cast<char>(0xEF), static_cast<char>(0xBF), static_cast<char>(0xBD)};

extern V16 qotrt_utf8_decode(V16 *args, int argc);

extern V16 qotrt_utf8_char_count(V16 *args, int argc);

// QOT 字符串即 UTF-8 字节序列（文件头不变式）→ utf8_encode 是直通。
// 保留原语位：跨语言口径（解释器 utf8_enc 的规范名迁移目标）与未来内部
// 表示重构的稳定接缝（§4.3 状态行）。
extern V16 qotrt_utf8_encode(V16 *args, int argc);

// ---------------------------------------------------------------------------
// C 组 · 字节基础（bytes_* 六条 + hex/base64/url 九条）
// ---------------------------------------------------------------------------
extern V16 qotrt_bytes_len(V16 *args, int argc);

extern V16 qotrt_bytes_slice(V16 *args, int argc);

extern V16 qotrt_bytes_byte_at(V16 *args, int argc);

extern V16 qotrt_bytes_find(V16 *args, int argc);

extern V16 qotrt_bytes_concat(V16 *args, int argc);

extern V16 qotrt_bytes_eq(V16 *args, int argc);

extern int qrt_hex_val(unsigned char c);

extern V16 qotrt_bytes_to_hex(V16 *args, int argc);

extern V16 qotrt_bytes_from_hex(V16 *args, int argc);

static const char QRT_B64TAB[64] = {
    'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M',
    'N', 'O', 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z',
    'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm',
    'n', 'o', 'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z',
    '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', '+', '/'};

extern V16 qotrt_bytes_to_base64(V16 *args, int argc);

extern bool qrt_b64_val(unsigned char c, int *out);

extern V16 qotrt_bytes_from_base64(V16 *args, int argc);

extern bool qrt_url_unreserved(unsigned char c);

extern V16 qotrt_url_encode(V16 *args, int argc);

extern V16 qotrt_url_decode(V16 *args, int argc);

// ---------------------------------------------------------------------------
// G 组 · 时间与调度（11 条；timer_after 缓议见节头）
// 约定：time_now = 整秒 F64；weekday 周一=0..周日=6；yday 1 起（两侧镜像）。
// ---------------------------------------------------------------------------
extern V16 qotrt_time_now(V16 *args, int argc);

extern V16 qotrt_time_monotonic(V16 *args, int argc);

extern V16 qotrt_time_now_ms(V16 *args, int argc);

extern V16 qotrt_time_monotonic_ms(V16 *args, int argc);

// 微秒档：ms 只有 1 ms 分辨率（4.000000 的真实区间是 3.5–4.5 ms，±12%），
// 5 ms 以下的基准在原分辨率下统计上不可判 —— 这两条是为「量得出」补的。
// 计时请用 monotonic：不受改系统时间/NTP 回拨影响（与 ms 档同口径）。
extern V16 qotrt_time_now_us(V16 *args, int argc);

extern V16 qotrt_time_monotonic_us(V16 *args, int argc);

extern void qrt_fill_date_parts(QDict *d, const std::tm *t);

extern V16 qotrt_time_date_parts(V16 *args, int argc);

extern V16 qotrt_time_utc_parts(V16 *args, int argc);

extern V16 qotrt_time_make(V16 *args, int argc);

// strftime 风格格式化（本地时区）。缓冲 512；溢出 → ""（失败哨兵）。
extern V16 qotrt_time_strftime(V16 *args, int argc);

// time_parse(s, fmt)：极简子集 %Y(4位) %m %d %H %M %S(各2位) + 字面字符
// （' ' 精确匹配一个空白字节）。前缀匹配（fmt 消耗完即可，尾部输入忽略）。
// 未指定字段的默认值 = 1900-01-01 00:00:00（本地时区）。失败 -1。
extern V16 qotrt_time_parse(V16 *args, int argc);

extern V16 qotrt_time_sleep_ms(V16 *args, int argc);

// 本地时区对给定时间戳的偏移（小时；含 DST）：mktime(local) - mkgmtime(gmt)。
extern V16 qotrt_time_zone_offset(V16 *args, int argc);

// ---------------------------------------------------------------------------
// H 组 · 系统与进程（21 条）
// 进程句柄 = 与文件表同款世代计数表（§4.0 句柄约定）。子进程 stdin 接
// /dev/null·NUL（读即 EOF）；stdout/stderr 经管道收集。
// ---------------------------------------------------------------------------

// ---- 命令行参数（main → qotrt_init_args 注册；args_get 取 argv[1..]）----
#if defined(_WIN32)
#ifdef QOT_RT_SPLIT
extern LPWSTR *qotrt_os_wargv;
#else
static LPWSTR *qotrt_os_wargv = nullptr;
#endif
#ifdef QOT_RT_SPLIT
extern int qotrt_os_wargc;
#else
static int qotrt_os_wargc = 0;
#endif
#endif
#ifdef QOT_RT_SPLIT
extern int qotrt_os_argc;
#else
static int qotrt_os_argc = 0;
#endif
#ifdef QOT_RT_SPLIT
extern char **qotrt_os_argv;
#else
static char **qotrt_os_argv = nullptr;
#endif

extern void qotrt_init_args(int argc, char **argv);

// QOTNative：懒探测缓存提升到文件作用域（原为函数内 static，宏翻转安全化）
#if defined(_WIN32)
typedef LPWSTR *(WINAPI *CmdLineToArgvWFn)(LPCWSTR, int *);
static CmdLineToArgvWFn qotrt_cmdline_fn = nullptr;
static bool qotrt_cmdline_probed = false;
#endif

extern V16 qotrt_args_get(V16 *args, int argc);

// ---- 环境变量（5 条）----
extern V16 qotrt_env_get(V16 *args, int argc);

#if defined(_WIN32)
extern bool qrt_putenv2(const char *k, const char *v);
#else
extern bool qrt_putenv2(const char *k, const char *v);
#endif

extern V16 qotrt_env_set(V16 *args, int argc);

extern V16 qotrt_env_unset(V16 *args, int argc);

extern V16 qotrt_env_list(V16 *args, int argc);

// env_expand：%VAR% / ${VAR} / $VAR 三形态；未知变量保留原样。
// 名字字符集 [A-Za-z0-9_]；不递归展开（策略归标准库）。
extern V16 qotrt_env_expand(V16 *args, int argc);

// ---- 进程表（世代计数；与文件表同款布局）----
struct QrtProc
{
    int64_t pid;
    bool exited;
    int64_t exit_code;
    QBuf out;
    QBuf err;
#if defined(_WIN32)
    HANDLE hproc;
    HANDLE rd_out;
    HANDLE rd_err;
#else
    int fd_out;
    int fd_err;
    bool reaped;
#endif
};

struct QrtProcSlot
{
    QrtProc *p;
    uint32_t gen;
    int32_t next_free;
};

#ifdef QOT_RT_SPLIT
extern QrtProcSlot *qotrt_ptab;
#else
static QrtProcSlot *qotrt_ptab = nullptr;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_ptab_cap;
#else
static int32_t qotrt_ptab_cap = 0;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_ptab_free;
#else
static int32_t qotrt_ptab_free = -1;
#endif

extern QrtProc *qotrt_proc_of(V16 *v);

extern bool qotrt_proc_alive_h(int32_t h);

extern int32_t qotrt_ptab_add(QrtProc *p);

extern void qotrt_ptab_remove(int32_t h);

// ---- Windows 命令行引号（MSVCRT 规则）----
extern void qrt_quote_arg(QBuf *b, const char *s, int32_t n);

extern QrtProc *qrt_proc_spawn_impl(const char *exe, int32_t elen, const char **argv, int32_t ac);

#if defined(_WIN32)
extern void qrt_drain_pipe(HANDLE h, QBuf *b);
#endif

#if !defined(_WIN32)
extern void qrt_drain_fd(int fd, QBuf *b);
#endif

// 等待进程结束（至多 timeout_ms；<0 = 无限）。返回 true = 已退出。
extern bool qrt_proc_wait_impl(QrtProc *p, int64_t timeout_ms);

extern V16 qotrt_proc_result_dict(QrtProc *p);

extern int32_t qrt_spawn_argv(const char *exe, int32_t elen, const char **argv, int32_t ac);

extern V16 qotrt_proc_run(V16 *args, int argc);

extern V16 qotrt_proc_shell(V16 *args, int argc);

extern V16 qotrt_proc_spawn(V16 *args, int argc);

extern V16 qotrt_proc_wait(V16 *args, int argc);

extern V16 qotrt_proc_kill(V16 *args, int argc);

extern V16 qotrt_proc_pid(V16 *args, int argc);

extern V16 qotrt_proc_is_running(V16 *args, int argc);

extern V16 qotrt_proc_exit_code(V16 *args, int argc);

// ---- cwd / hostname / username ----
extern V16 qotrt_cwd(V16 *args, int argc);

extern V16 qotrt_cwd_set(V16 *args, int argc);

extern V16 qotrt_hostname(V16 *args, int argc);

// QOTNative：懒探测缓存提升到文件作用域（原为函数内 static，宏翻转安全化）
#if defined(_WIN32)
typedef BOOL(WINAPI * GetUserNameWFn)(LPWSTR, LPDWORD);
static GetUserNameWFn qotrt_username_fn = nullptr;
static bool qotrt_username_probed = false;
#endif

extern V16 qotrt_username(V16 *args, int argc);

// ---- 三条流原语（不经 output 的格式化；字节语义）----
extern V16 qotrt_stdout_write(V16 *args, int argc);

extern V16 qotrt_stderr_write(V16 *args, int argc);

extern V16 qotrt_stdin_read_line(V16 *args, int argc);

// ---------------------------------------------------------------------------
// K 组 · 类型与错误
// ---------------------------------------------------------------------------
// 句柄存活判定（文件表 + 进程表；§4.0 句柄=数字的固有模糊性：恰好等于
// 活跃句柄值的普通数字也会被判成 handle —— 可观测口径，两侧镜像一致）。
// FFI 句柄表（L 组，定义在文件尾）——前置声明供句柄存活判定
struct QrtFfiLib;
struct QrtFfiSym;
static QrtFfiLib *qotrt_ffi_lib_of(V16 *v);
static QrtFfiSym *qotrt_ffi_sym_of(V16 *v);
struct QrtSock;
static QrtSock *qotrt_sock_of(V16 *v);
// 插件表（L2 组，定义在 FFI 节之后）——同款前置声明
struct QrtPlugSlot;
static QrtPlugSlot *qotrt_plug_of(V16 *v);

extern bool qotrt_handle_alive(V16 *v);

extern const char *qotrt_type_name(V16 *v);

extern V16 qotrt_type_of(V16 *args, int argc);

extern V16 qotrt_type_is(V16 *args, int argc);

extern V16 qotrt_is_null(V16 *args, int argc);

extern V16 qotrt_is_array(V16 *args, int argc);

extern V16 qotrt_is_dict(V16 *args, int argc);

extern V16 qotrt_is_string(V16 *args, int argc);

extern V16 qotrt_is_bool(V16 *args, int argc);

extern V16 qotrt_is_handle(V16 *args, int argc);

// 数值化：NUM/BOOL 原样；其余按 tostring 后走 str_to_num 的同一严格解析
// （qrt_parse_num：裁空白 + 全串消耗），不可解析 -1 —— 与 num_is_valid 同族口径。
extern V16 qotrt_to_num(V16 *args, int argc);

// 布尔化 = 语言条件判定口径（同 qrt_truthy_of，err/闭包/容器为真）
extern V16 qotrt_to_bool(V16 *args, int argc);

// 数组化：数组原样；null → null（无意义）；其余标量 → [v]
extern V16 qotrt_to_array(V16 *args, int argc);


#if !defined(_WIN32)
#include <dlfcn.h>
#endif

struct QrtFfiLib
{
#if defined(_WIN32)
    HMODULE mod;
#else
    void *mod;
#endif
};

struct QrtFfiLibSlot
{
    QrtFfiLib *p;
    uint32_t gen;
    int32_t next_free;
};

#ifdef QOT_RT_SPLIT
extern QrtFfiLibSlot *qotrt_ffitab;
#else
static QrtFfiLibSlot *qotrt_ffitab = nullptr;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_ffitab_cap;
#else
static int32_t qotrt_ffitab_cap = 0;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_ffitab_free;
#else
static int32_t qotrt_ffitab_free = -1;
#endif

struct QrtFfiSym
{
    void *fn;      // 函数地址（farproc）
    int32_t lib;   // 所属 lib 槽下标（ffi_free 时按它批量失效）
    // 【PROMAX-F1】类型数组解析缓存：typed ffi_call 的逐项 prim_bytes +
    // memcpy + NUL 终结是每次调用的固定税（类型串不变时纯浪费）。键 =
    // QArr 对象指针 + 元素 QStr 指针串（字符串不可变 ⇒ 指针相同 ⇒ 内容
    // 相同），比对 8 次指针等价于免全部解析。
    const QArr *tc_arr;   // 上次的类型数组对象（nullptr = 无缓存）
    const void *tc_ptrs[9];
    int32_t tc_n;
    char tc_codes[9][16];
    int tc_ret_fam;
};

struct QrtFfiSymSlot
{
    QrtFfiSym *p;
    uint32_t gen;
    int32_t next_free;
};

#ifdef QOT_RT_SPLIT
extern QrtFfiSymSlot *qotrt_fsymtab;
#else
static QrtFfiSymSlot *qotrt_fsymtab = nullptr;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_fsymtab_cap;
#else
static int32_t qotrt_fsymtab_cap = 0;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_fsymtab_free;
#else
static int32_t qotrt_fsymtab_free = -1;
#endif

// 上一次 FFI 错误（固定缓冲；单线程假设同全运行时）
#ifdef QOT_RT_SPLIT
extern char qotrt_ffi_err[256];
#else
static char qotrt_ffi_err[256];
#endif

extern void qotrt_ffi_seterr(const char *msg);

extern void qotrt_ffi_clearerr(void);

// 槽表（文件表同款：0 恒无效；add 复用空闲链；remove gen++ 断复用）
extern int32_t qotrt_ffitab_add(QrtFfiLib *p);

extern int32_t qotrt_fsymtab_add(QrtFfiSym *p);

extern QrtFfiLib *qotrt_ffi_lib_of(V16 *v);

extern QrtFfiSym *qotrt_ffi_sym_of(V16 *v);

extern void qotrt_ffi_lib_slot_remove(int32_t h);

extern void qotrt_ffi_sym_slot_remove(int32_t h);

// ffi_abi_version()：v2 = M7 冻结（混族分派器 + 原生插件 ABI，docs/）。
// 插件按它判兼容；后续语义/布局变更必须 bump。
extern V16 qotrt_ffi_abi_version(V16 *args, int argc);

extern V16 qotrt_ffi_load(V16 *args, int argc);

extern V16 qotrt_ffi_sym(V16 *args, int argc);

// 类型码 → 家族：0=浮点族 1=整型族 -1=未知
extern int qrt_ffi_family(const char *t);

// QOTNative：码表载体提升文件作用域（原为 qrt_ffi_types 内 static）
static const char *qrt_ffi_types_buf[9]; // [0]=返回码 [1..]=实参码
// QOTNative：ffi_call_impl 缓存命中时的 tbuf 载体提升文件作用域（指向 sym->tc_codes）
static const char *qotrt_ffi_cache_buf[9];

// types 数组（QOT 字符串数组）→ C 侧码表；返回参数个数（不含返回码），
// ret 家族经 out；失败 nullptr。
extern const char **qrt_ffi_types(V16 *tv, int32_t *out_n, char (*codes)[16],
                                  int32_t max_n, int *ret_fam);

// 实参数值化：i32/i64/ptr → int64；str → 临时 NUL 串指针（副本记入 temps，
// 调用后统一释放）。失败（非数值/数组越界）返回 false。
extern bool qrt_ffi_int_arg(V16 *v, int64_t *out, char **temps, int32_t ti);

// ---- v2 混族分派器（M7）----
// 掩码位 i = 实参 i 是否 f64（1 → XMM/浮点寄存器类；0 → GP/整型·指针类）。
// 每个 (掩码, 返回类) 组合实例化一个「固定 8 参原型」的转型直调：被调方只读
// 自己声明的个数，多余槽传 0；调用方按 8 参建帧/清帧，两侧平衡（Win64 与
// SysV x64 均成立；多余实参为被调 ABI 明文忽略项）。256 掩码 × 2 返回类
// 全枚举 —— 无 libffi、无 JIT、无内联汇编。分派 = 线性比较链（≤255 次
// 整数比较，FFI 调用本身 µs 级，成本可忽略）。模板形态用部分特化递归
// （Live=false 为编译期递归底），不依赖 C++17 if-constexpr，MSVC 回退管线同源。
#include <type_traits>

// QOTNative：FFI 模板区在 qotrt_lib.cpp（QOT_RT_LIB_EXPORT）下暂时还原
// 字面 static —— extern "C" 链接性不能修饰模板/模板成员；模板实例化
// 本就是 COMDAT/weak 符号，静态库可解析，无需 extern 化。普通 TU 无感。
#ifdef QOT_RT_LIB_EXPORT
#pragma push_macro("static")
#undef static
#endif

template <int M, int I>
struct QrtFfiArgT
{
    using T = typename std::conditional<((M >> I) & 1) != 0, double, int64_t>::type;
};

template <int M, int I>
static inline typename QrtFfiArgT<M, I>::T qrt_ffi_sel(const int64_t *iv,
                                                       const double *dv)
{
    if ((M >> I) & 1)
        return dv[I];
    return static_cast<int64_t>(iv[I]);
}

template <int M>
struct QrtFfiCall
{
    static int64_t g(void *fn, const int64_t *iv, const double *dv)
    {
        typedef int64_t (*F)(typename QrtFfiArgT<M, 0>::T,
                             typename QrtFfiArgT<M, 1>::T,
                             typename QrtFfiArgT<M, 2>::T,
                             typename QrtFfiArgT<M, 3>::T,
                             typename QrtFfiArgT<M, 4>::T,
                             typename QrtFfiArgT<M, 5>::T,
                             typename QrtFfiArgT<M, 6>::T,
                             typename QrtFfiArgT<M, 7>::T);
        F f = reinterpret_cast<F>(fn);
        return f(qrt_ffi_sel<M, 0>(iv, dv), qrt_ffi_sel<M, 1>(iv, dv),
                 qrt_ffi_sel<M, 2>(iv, dv), qrt_ffi_sel<M, 3>(iv, dv),
                 qrt_ffi_sel<M, 4>(iv, dv), qrt_ffi_sel<M, 5>(iv, dv),
                 qrt_ffi_sel<M, 6>(iv, dv), qrt_ffi_sel<M, 7>(iv, dv));
    }
    static double d(void *fn, const int64_t *iv, const double *dv)
    {
        typedef double (*F)(typename QrtFfiArgT<M, 0>::T,
                            typename QrtFfiArgT<M, 1>::T,
                            typename QrtFfiArgT<M, 2>::T,
                            typename QrtFfiArgT<M, 3>::T,
                            typename QrtFfiArgT<M, 4>::T,
                            typename QrtFfiArgT<M, 5>::T,
                            typename QrtFfiArgT<M, 6>::T,
                            typename QrtFfiArgT<M, 7>::T);
        F f = reinterpret_cast<F>(fn);
        return f(qrt_ffi_sel<M, 0>(iv, dv), qrt_ffi_sel<M, 1>(iv, dv),
                 qrt_ffi_sel<M, 2>(iv, dv), qrt_ffi_sel<M, 3>(iv, dv),
                 qrt_ffi_sel<M, 4>(iv, dv), qrt_ffi_sel<M, 5>(iv, dv),
                 qrt_ffi_sel<M, 6>(iv, dv), qrt_ffi_sel<M, 7>(iv, dv));
    }
};

// 掩码 → 实例化链；Live=false（M<0）为编译期递归底，运行期不可达
// （掩码恒 ∈ [0,255]，M==0 档必然命中）。
template <int M, bool Live>
struct QrtFfiDisp
{
    static int64_t g(int, void *, const int64_t *, const double *)
    {
        return 0;
    }
    static double d(int, void *, const int64_t *, const double *)
    {
        return 0.0;
    }
};
template <int M>
struct QrtFfiDisp<M, true>
{
    static int64_t g(int mask, void *fn, const int64_t *iv, const double *dv)
    {
        if (M == mask)
            return QrtFfiCall<M>::g(fn, iv, dv);
        return QrtFfiDisp<M - 1, (M - 1 >= 0)>::g(mask, fn, iv, dv);
    }
    static double d(int mask, void *fn, const int64_t *iv, const double *dv)
    {
        if (M == mask)
            return QrtFfiCall<M>::d(fn, iv, dv);
        return QrtFfiDisp<M - 1, (M - 1 >= 0)>::d(mask, fn, iv, dv);
    }
};

#ifdef QOT_RT_LIB_EXPORT
#pragma pop_macro("static")
#endif

extern V16 qotrt_ffi_call_impl(V16 *args, int argc, bool typed);

extern V16 qotrt_ffi_call(V16 *args, int argc);

extern V16 qotrt_ffi_call_v(V16 *args, int argc);

extern V16 qotrt_ffi_free(V16 *args, int argc);

extern V16 qotrt_ffi_last_error(V16 *args, int argc);

extern V16 qotrt_ffi_str(V16 *args, int argc);

extern V16 qotrt_ffi_ptr(V16 *args, int argc);

// ============================================================ L2 组 · 原生插件
// M7 冻结（v2 · 0）：公共头 ot-asset/c/plugin/qot_plugin_abi.h 的
// 宿主侧实现 + 运行期装载/调用面。契约（冻结文档 = docs/ §插件）：
//   * 插件 = 导出 `int qot_plugin_init(const qot_plugin_api*)` 的动态库，
//     init 期内经 api->reg 注册若干 (name, fn, argc, doc)；返回值必须等于
//     成功注册个数，负数 = 自认失败 —— 违反即回滚 + 卸载（不静默半装载）；
//   * 插件函数签名 = qot_plugin_fn（ret 出参 + api + 只读 args + argc）；
//   * 函数名跨插件全局唯一；plugin_free 摘除该插件全部注册并 gen++ 断复用；
//   * 错误通道 = FFI 同一条：api->set_error → plugin_call 得 null +
//     ffi_last_error()（文本两侧各自持有，差分只断非空 —— S-13 同律）；
//   * 注册表/插件表 = 池外长生命周期（xalloc 对账 free），句柄与文件/FFI
//     表同款世代计数；可移植插件只经 api 访问值（直读 V16 布局仅 qotrt 宿主
//     有效，不受公共头保护）。
// ---- 8< BEGIN QOT_PLUGIN_ABI（与 ot-asset/c/plugin/qot_plugin_abi.h 逐字节同步；test_ffi_abi 钉住）----
#ifndef QOT_PLUGIN_ABI_H
#define QOT_PLUGIN_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ABI 版本：v1 = CP-4 的 C 标量调用面（ffi_*）；v2 = M7 冻结（混族
 * ffi_call_v 分派器 + 本插件 ABI）。插件按它判兼容。 */
#define QOT_PLUGIN_ABI_VERSION 2u

/* qot_value 标签（V16 布局的 t 字段；宿主私有标签不进本表） */
#define QOT_VT_NONE 0
#define QOT_VT_NULL 1
#define QOT_VT_BOOL 2
#define QOT_VT_NUM 3
#define QOT_VT_STR 4
#define QOT_VT_ARR 5
#define QOT_VT_DICT 6

/* 值 = 16 字节（tag + pad + 8B 载荷）。**可移植插件只准经 api 访问值**，
 * 不许直接解引用 u.p（那是宿主私有布局：QStr/QArr/QDict 结构与池分配）；
 * 直读布局只对 qotrt 宿主有效，且不受本头保护。 */
typedef struct qot_value
{
    uint8_t t;
    uint8_t pad[7];
    union
    {
        double d;
        void *p;
    } u;
} qot_value;

/* 插件函数签名：ret 为返回值出参（插件必须写或不写=null）；args 指向
 * argc 个连续 qot_value（只读，仅在本次调用内有效）。 */
struct qot_plugin_api;
typedef void (*qot_plugin_fn)(qot_value *ret, const struct qot_plugin_api *api,
                              const qot_value *args, int argc);

/* 宿主提供的能力面（v2 冻结，18 个成员 = 8B 头 + 17 指针；新字段只能
 * 尾部追加）。sizeof(qot_plugin_api) = 144（x64），下方有编译期探针。 */
typedef struct qot_plugin_api
{
    uint32_t abi_version; /* 恒 QOT_PLUGIN_ABI_VERSION */
    uint32_t reserved;    /* 0 */

    /* ---- 值构造（写入 out/ret；宿主在 qot 堆上按需分配） ---- */
    void (*set_null)(qot_value *v);
    void (*set_bool)(qot_value *v, int b);
    void (*set_num)(qot_value *v, double d);
    /* 拷贝进宿主串；len < 0 → 按 NUL 结尾测定（有界 1MB）；len 超界截断 */
    void (*set_str)(qot_value *v, const char *s, int64_t len);

    /* ---- 值访问（借用引用，仅在本次插件函数调用内有效） ---- */
    int (*tag_of)(const qot_value *v); /* QOT_VT_* */
    double (*num_of)(const qot_value *v);      /* 非数值 → 0.0 */
    int (*bool_of)(const qot_value *v);        /* 非布尔 → 0 */
    /* 字符串内容（**非 NUL 结尾**，以 *len 为准）；非字符串 → NULL、*len=-1 */
    const char *(*str_of)(const qot_value *v, int64_t *len);

    /* ---- 容器访问（只读借用；非对应容器 → -1 / NULL） ---- */
    int64_t (*arr_len)(const qot_value *v);
    const qot_value *(*arr_at)(const qot_value *v, int64_t i); /* 越界 → NULL */

    /* ---- 容器构造 ---- */
    void (*arr_new)(qot_value *out);
    void (*arr_push)(qot_value *arr, const qot_value *v);
    void (*dict_new)(qot_value *out);
    /* k 为 UTF-8 字节串（无需 NUL，klen 按 C 串语义读；有界 1MB） */
    void (*dict_set)(qot_value *d, const char *k, const qot_value *v);
    /* 命中 → *out = 值、返回 1；未命中/非字典 → 返回 0、*out = null */
    int (*dict_get)(const qot_value *d, const char *k, qot_value *out);

    /* ---- 错误通道（文本挂宿主 ffi_last_error()；plugin_call 返回 null） ---- */
    void (*set_error)(const char *msg);

    /* ---- 注册（仅在 qot_plugin_init 内调用；name 全局唯一） ----
     * 返回 1 = 成功；0 = 失败（空名 / 重名 / 越界 argc）。 */
    int (*reg)(const char *name, qot_plugin_fn fn, int argc, const char *doc);
} qot_plugin_api;

/* 布局探针（两侧各钉一份：任一副本单方面改结构 → 这里先炸） */
typedef char qot_plugin_api_size_probe[(sizeof(qot_plugin_api) == 144) ? 1 : -1];

/* 插件导出入口：加载时宿主调用一次。返回值 = 成功注册的函数个数
 * （必须与 reg 成功次数一致，否则宿主判定 init 失败并回滚）；
 * 负数 = 插件自认失败（宿主卸载并报错）。允许返回 0（无函数插件）。 */
#if defined(_WIN32)
#define QOT_PLUGIN_EXPORT __declspec(dllexport)
#else
#define QOT_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

/* 线程契约：插件函数只会在装载它的 QOT 主线程被调用；插件不得把
 * qot_value/宿主指针交给其他线程使用。 */
QOT_PLUGIN_EXPORT int qot_plugin_init(const qot_plugin_api *api);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* QOT_PLUGIN_ABI_H */
// ---- 8< END QOT_PLUGIN_ABI ----

struct QrtPlugSlot
{
    void *mod;
    uint32_t gen;
    int32_t next_free;
};

#ifdef QOT_RT_SPLIT
extern QrtPlugSlot *qotrt_plugtab;
#else
static QrtPlugSlot *qotrt_plugtab = nullptr;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_plugtab_cap;
#else
static int32_t qotrt_plugtab_cap = 0;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_plugtab_free;
#else
static int32_t qotrt_plugtab_free = -1;
#endif

struct QrtPlugFn
{
    char *name;
    int32_t name_len; // 含 NUL 的精确分配尺寸（xfree 对账）
    qot_plugin_fn fn;
    int32_t argc;
    char *doc; // 可为 NULL
    int32_t doc_len;
    int32_t owner; // 插件槽下标（plugin_free 批量摘除）
};

#ifdef QOT_RT_SPLIT
extern QrtPlugFn *qotrt_pfn;
#else
static QrtPlugFn *qotrt_pfn = nullptr;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_pfn_cap;
#else
static int32_t qotrt_pfn_cap = 0;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_pfn_len;
#else
static int32_t qotrt_pfn_len = 0;
#endif
// init 期“正在装载的插件槽”（reg 回调据此记账；装载完置 -1）
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_pfn_loading;
#else
static int32_t qotrt_pfn_loading = -1;
#endif

// ---- api 实现（公共头回调逐一落地；借用引用仅在调用内有效） ----
extern void qrt_plug_set_null(qot_value *v);

extern void qrt_plug_set_bool(qot_value *v, int b);

extern void qrt_plug_set_num(qot_value *v, double d);

extern void qrt_plug_set_str(qot_value *v, const char *s, int64_t len);

extern int qrt_plug_tag_of(const qot_value *v);

extern double qrt_plug_num_of(const qot_value *v);

extern int qrt_plug_bool_of(const qot_value *v);

extern const char *qrt_plug_str_of(const qot_value *v, int64_t *len);

extern int64_t qrt_plug_arr_len(const qot_value *v);

extern const qot_value *qrt_plug_arr_at(const qot_value *v, int64_t i);

extern void qrt_plug_arr_new(qot_value *out);

extern void qrt_plug_arr_push(qot_value *arr, const qot_value *v);

extern void qrt_plug_dict_new(qot_value *out);

extern void qrt_plug_dict_set(qot_value *d, const char *k, const qot_value *v);

extern int qrt_plug_dict_get(const qot_value *d, const char *k, qot_value *out);

extern void qrt_plug_set_error(const char *msg);

extern char *qrt_plug_dup(const char *s, int32_t *out_len, int32_t cap);

extern int qrt_plug_reg(const char *name, qot_plugin_fn fn, int argc,
                        const char *doc);

static const qot_plugin_api qotrt_plugin_api = {
    QOT_PLUGIN_ABI_VERSION,
    0u,
    &qrt_plug_set_null,
    &qrt_plug_set_bool,
    &qrt_plug_set_num,
    &qrt_plug_set_str,
    &qrt_plug_tag_of,
    &qrt_plug_num_of,
    &qrt_plug_bool_of,
    &qrt_plug_str_of,
    &qrt_plug_arr_len,
    &qrt_plug_arr_at,
    &qrt_plug_arr_new,
    &qrt_plug_arr_push,
    &qrt_plug_dict_new,
    &qrt_plug_dict_set,
    &qrt_plug_dict_get,
    &qrt_plug_set_error,
    &qrt_plug_reg,
};

// ---- 注册表维护（memmove 保注册序；plugin_free 按属主批量摘除） ----
extern void qrt_plugfn_remove_at(int32_t idx);

extern void qrt_plugfn_remove_owner(int32_t owner);

// ---- 插件表（FFI lib 表同款：0 恒无效；add 复用空闲链；remove gen++） ----
extern int32_t qotrt_plugtab_add(void *mod);

extern void qotrt_plugtab_slot_remove(int32_t h);

extern QrtPlugSlot *qotrt_plug_of(V16 *v);

extern int32_t qotrt_plug_slot_of(QrtPlugSlot *plug);

// ---- 四条语言面原语 ----
extern V16 qotrt_plugin_load(V16 *args, int argc);

extern V16 qotrt_plugin_call(V16 *args, int argc);

extern V16 qotrt_plugin_free(V16 *args, int argc);

extern V16 qotrt_plugin_names(V16 *args, int argc);

// ================================================================ O 组 · 网络
// P0.3（0）§4.9：TCP 14 + DNS 1 + UDP 3 = 18 条（tls_connect 留口
// FFI，不在此）。纪律与 file/ffi 同源：
//   * 句柄 = 数字（本进程槽表下标，1 起；gen 世代 + next_free 空闲链，
//     close 即失效 —— 世代断复用与 file/ffi 同律；差分用例不打印裸句柄）；
//   * 失败契约按规格：建/收侧 null、连接类 false、发送 -1、接收 ""；
//   * 字符串 = 字节序列（D-12）：recv/recv_line 原样字节，不验 UTF-8；
//   * recv_line 按字节逐读，剥一个行尾 \n（连 \r 一并），上限 64KB；
//   * bind 恒设 SO_REUSEADDR（本地回环测试/代理重启友好；v0 仅限本机面）；
//   * 超时经 socket_set_timeout（SO_RCVTIMEO/SO_SNDTIMEO），0 = 还原阻塞；
//   * v0 = AF_INET（IPv4）；socket_resolve 只产 v4 面（跨引擎一致性优先，
//     IPv6 面随 M 级 ABI 审查放开）；
//   * WSAStartup 懒初始化（首次 socket_* 调用；进程生命周期一次）。
#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET qrt_net_sock_t;
#define QRT_NET_SOCK_INVALID INVALID_SOCKET
typedef int qrt_net_socklen_t;
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <cerrno>
typedef int qrt_net_sock_t;
#define QRT_NET_SOCK_INVALID (-1)
typedef socklen_t qrt_net_socklen_t;
#endif

// QOTNative：WSAStartup 懒初始化标志提升文件作用域（原为函数内 static，宏翻转安全化）
static bool qotrt_net_init_done = false;

extern bool qotrt_net_init();

// v4 点分解析/格式化：手写（inet_pton/inet_ntop 是 Vista+ API，MinGW 按
// _WIN32_WINNT 裁剪声明且宏被 windows.h 链提前定型 —— 零版本依赖最稳；
// inet_addr 弃用：对 "255.255.255.255" 返回 INADDR_NONE 误判）。
extern bool qotrt_net_parse_ipv4(const char *s, in_addr *out);

extern void qotrt_net_ipv4_str(const in_addr *a, char *out, int outsz);

// TLS 客户端端点（平台后端在 qot_tls.h：Windows SChannel / POSIX OpenSSL）。
// 放在这里：句柄模型与 socket_* 同槽表，socket_send/recv/close 直接分支到 TLS。
#include "qot_tls.h"

struct QrtSock
{
    qrt_net_sock_t fd;
    bool udp;
    QrtTls *tls; // nullptr = 明文；非空 = 该句柄的收发全部走 TLS
    char peer[64]; // 最近对端 "ip:port"（accept/recvfrom 填充；remote_addr 用）
    int32_t timeout_ms; // 收发与 accept 的超时（0 = 阻塞）。accept 不受
                        // SO_RCVTIMEO 约束（Windows 明确不、POSIX 不保证）——
                        // 统一经 select() 实现跨平台一致的超时语义
};

struct QrtSockSlot
{
    QrtSock *p;
    uint32_t gen;
    int32_t next_free;
};

#ifdef QOT_RT_SPLIT
extern QrtSockSlot *qotrt_stab;
#else
static QrtSockSlot *qotrt_stab = nullptr;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_stab_cap;
#else
static int32_t qotrt_stab_cap = 0;
#endif
#ifdef QOT_RT_SPLIT
extern int32_t qotrt_stab_free;
#else
static int32_t qotrt_stab_free = -1;
#endif

extern int32_t qotrt_stab_add(QrtSock *p);

extern QrtSock *qotrt_sock_of(V16 *v);

extern void qotrt_sock_slot_remove(int32_t h);

extern void qotrt_sock_set_peer(QrtSock *p, const sockaddr_in *a);

// host → IPv4 sockaddr_in。host 为空/"*"/"0.0.0.0" → INADDR_ANY。
// 数字点分直接 inet_pton（快路径）；其余 getaddrinfo（AI_NUMERICHOST 不设，
// 允许主机名 —— connect/udp_send 的 host 语义一致）。
extern bool qotrt_net_host_addr(const char *host, int port, sockaddr_in *out);

extern V16 qotrt_socket_new(V16 *args, int argc);

extern V16 qotrt_socket_connect(V16 *args, int argc);

extern V16 qotrt_socket_bind(V16 *args, int argc);

extern V16 qotrt_socket_listen(V16 *args, int argc);

extern V16 qotrt_socket_accept(V16 *args, int argc);

extern V16 qotrt_socket_send(V16 *args, int argc);

extern V16 qotrt_socket_send_all(V16 *args, int argc);

extern V16 qotrt_socket_recv(V16 *args, int argc);

extern V16 qotrt_socket_recv_line(V16 *args, int argc);

extern V16 qotrt_socket_close(V16 *args, int argc);

extern V16 qotrt_socket_set_timeout(V16 *args, int argc);

extern V16 qotrt_socket_set_nodelay(V16 *args, int argc);

// "ip:port"（v4）。TCP：getsockname/getpeername 即时查询；UDP：recvfrom 后
// 的最近对端（远端未知时 ""）。
extern V16 qotrt_sock_addr_impl(V16 *args, bool remote);

extern V16 qotrt_socket_local_addr(V16 *args, int argc);

extern V16 qotrt_socket_remote_addr(V16 *args, int argc);

extern V16 qotrt_socket_resolve(V16 *args, int argc);

extern V16 qotrt_socket_udp_new(V16 *args, int argc);

extern V16 qotrt_socket_udp_send(V16 *args, int argc);

extern V16 qotrt_socket_udp_recv(V16 *args, int argc);

// 【PROMAX-NET】select 多路复用：句柄数组 + 超时 ms → 就绪句柄数组。
// 读就绪面（accept/可读/对端关闭全算就绪——关闭由后续 recv 的 "" 判定，
// 与 recv 的 EOF 契约闭合）。v0 契约：
//   * 入参非数组/超时非法 → null；句柄集中非法项跳过（不炸）；
//   * 就绪数组是新数组（入参不变）；超时/错误 → 空数组（语义：无就绪，
//     与"错误"不可区分——调用方拿 recv 结果判定真伪）；
//   * 句柄数上限 FD_SETSIZE-1（Windows 63 / POSIX 1023），超限忽略
//     （std.net 的 http_server v0 按 63 并发设计，超出走排队）。
extern V16 qotrt_socket_select(V16 *args, int argc);

// ================================================================ O 组 · TLS 客户端
// docs/QOT-HTTPS端点能力-规格与验收.md §4.1/§4.2。纪律与 socket_* 同源：
//   * 句柄与 socket_* 同一槽表（tls_connect 返回新句柄，tls_upgrade 不换句柄）；
//   * 失败契约：建/查侧 null、升级 false、pending 0、诊断串 ""；
//   * 失败一律 fail-closed：调用方（std/net）绝不回退明文；
//   * 错误文本走单实例 qotrt_tls_err（`stage: detail`），跨 TU 同一份（§5.3）。
// alpn：0 = {h2, http/1.1}（默认，兼容旧行为）
//       1 = 仅 http/1.1（HTTP/1.1 客户端必须用这个：否则服务器选中 h2 后
//           收到 "GET / HTTP/1.1" 直接拒绝 —— 见 tls_connect_h1）
extern V16 qotrt_tls_connect_alpn(V16 *args, int argc, int alpn);

// tls_connect：默认 ALPN = {h2, http/1.1}（HTTP/2 客户端用）
extern V16 qotrt_tls_connect(V16 *args, int argc);

// tls_connect_h1：只声明 http/1.1。std/net 的 HTTP/1.1 客户端必须用它 ——
// 否则服务器按 ALPN 选中 h2，随后的 "GET / HTTP/1.1" 会被 h2 端点拒绝
// （表现是 status=0 / 0 字节，看起来像「服务器挂了」）。
extern V16 qotrt_tls_connect_h1(V16 *args, int argc);

extern V16 qotrt_tls_upgrade(V16 *args, int argc);

extern V16 qotrt_tls_pending(V16 *args, int argc);

extern V16 qotrt_tls_peer_subject(V16 *args, int argc);

extern V16 qotrt_tls_cipher(V16 *args, int argc);


// ---- HTTP/2 内建（RFC 7541 Huffman 解码） ----
// 数据来自 RFC 7541 Appendix B：257 项，每项 10 hex（2 位 bits + 8 位 code）。
// 放在 C++ 侧是为了避免 QOT 层 257 项数组/字典初始化在 AOT 展开导致编译爆炸。
// 返回解码后的字节串；失败返回 ""。
extern V16 qotrt_h2_huffman(V16 *args, int argc);

// ALPN 协商结果："h2" / "http/1.1" / ""（坏句柄与未协商均为 ""）
extern V16 qotrt_tls_alpn(V16 *args, int argc);

extern V16 qotrt_tls_last_error(V16 *args, int argc);
