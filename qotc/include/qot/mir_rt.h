// QOT-MIR 薄运行时桥：QOT-MIR 生成代码（QBE）与直译器共同调用的 C ABI。
//
// 设计 §2.1：运行期只做数值原语、Retain/Release/Drop 计数、分配器、着陆。
// 本轮桥接函数以指针传递 16 字节动态值（V16 布局）：
//   struct QotMirV16 { uint8_t t; uint8_t pad[7]; union { double d; long long i; void* p; } u; };
// C ABI 全部只用标量/指针参数，QBE 可直接生成 call，C++ 桥内部转调既有
// qotrt_* 语义实现（同一份语义，不另写第二套）。
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 16 字节动态值（与 QOT 运行时 V16 布局逐位一致：byte tag + 7 pad + 8 字节负载）。
typedef struct QotMirV16 {
    alignas(8) unsigned char bytes[16];
} QotMirV16;

// V16 tag 常量（与 qot_aot_runtime.h 的 QotType 一致）。
enum QotMirTag {
    QMIR_VT_NONE = 0,
    QMIR_VT_NULL = 1,
    QMIR_VT_BOOL = 2,
    QMIR_VT_NUM = 3,
    QMIR_VT_STR = 4,
    QMIR_VT_ARR = 5,
    QMIR_VT_DICT = 6,
    QMIR_VT_CLOSURE = 7,
    QMIR_VT_ERR = 8,
    QMIR_VT_ENV = 9,
    QMIR_VT_OBJ = 10,
    QMIR_VT_INT = 11,
};

// 内建函数 id（QBE/直译器共用；由 AST lower 映射 QOT 内建名）。
enum QotMirBuiltin {
    QMIR_BI_NONE = 0,
    QMIR_BI_OUTPUT = 1,
    QMIR_BI_NUM_TO_STR_INT = 2,
    QMIR_BI_NUM_TO_STR = 3,
    QMIR_BI_GLEN = 4,
    QMIR_BI_STR_TO_NUM = 5,
    QMIR_BI_INT_TO_STR = 6,
    QMIR_BI_IS_NUMBER = 7,
    QMIR_BI_TYPE = 8,
    QMIR_BI_STR = 9,
    QMIR_BI_LEN = 10,
    QMIR_BI_PUSH = 11,
    QMIR_BI_INT_DIV = 12,
    QMIR_BI_INT_MOD = 13,
    // Round 3：容器构造/下标（由 AST→MIR 对数组/字典字面量与下标读写发射）
    QMIR_BI_ARR_NEW = 14,
    QMIR_BI_DICT_NEW = 15,
    QMIR_BI_INDEX_GET = 16,
    QMIR_BI_INDEX_SET = 17,
    QMIR_BI_BIT_AND = 18,
    QMIR_BI_BIT_OR = 19,
    QMIR_BI_BIT_XOR = 20,
    QMIR_BI_BIT_NOT = 21,
    QMIR_BI_BIT_SHL = 22,
    QMIR_BI_BIT_SHR = 23,
    QMIR_BI_ITER_LEN = 24,
    QMIR_BI_FOR_KEYS = 25,
    // 通用内建名字分派（builtins.toml 全量 563 项，见 qotmir_builtins_gen.cpp）
    QMIR_BI_BY_NAME = 26,
    // Round 5：显式 Env / 闭包 / 对象模型 / 动态分派（由 AST→MIR 发射的内部内建）
    QMIR_BI_ENV_NEW = 27,
    QMIR_BI_ENV_GET = 28,
    QMIR_BI_ENV_SET = 29,
    QMIR_BI_ENV_UP_GET = 30,
    QMIR_BI_ENV_UP_SET = 31,
    QMIR_BI_CLOSURE_NEW = 32,
    QMIR_BI_DYN_CALL = 33,
    QMIR_BI_OBJ_NEW = 34,
    QMIR_BI_OBJ_GET = 35,
    QMIR_BI_OBJ_SET = 36,
    QMIR_BI_METHOD_CALL = 37,
    QMIR_BI_NONE_VAL = 38,
    QMIR_BI_LOGIC_OP = 39,
};

// 协议方法全局方法号固定前缀（MirModule/Lowerer 与运行期两端共用；不在表里的
// 方法从 QMIR_PMID_COUNT 起顺序编号）。
enum QotMirProtoMid {
    QMIR_PMID_ADD = 0,
    QMIR_PMID_SUB = 1,
    QMIR_PMID_MUL = 2,
    QMIR_PMID_DIV = 3,
    QMIR_PMID_MOD = 4,
    QMIR_PMID_EQ = 5,
    QMIR_PMID_INDEX_GET = 6,
    QMIR_PMID_INDEX_SET = 7,
    QMIR_PMID_FOR_KEYS = 8,
    QMIR_PMID_ITER_LEN = 9,
    QMIR_PMID_TO_STR = 10,
    QMIR_PMID_LT = 11,
    QMIR_PMID_LE = 12,
    QMIR_PMID_GT = 13,
    QMIR_PMID_GE = 14,
    QMIR_PMID_NE = 15,
    QMIR_PMID_COUNT = 16,
};

// ---- 动态值构造（写 *out）----
void qotmir_const_none(void* out);
void qotmir_const_null(void* out);
void qotmir_const_int(void* out, long long v);
void qotmir_const_num(void* out, double v);
void qotmir_const_bool(void* out, int b);
void qotmir_const_str(void* out, const char* s, long long len);

// ---- 动态域运算（语义 = 既有 qotrt_arith/unary/index_*）----
void qotmir_arith(int op, const void* l, const void* r, void* out);
void qotmir_unary(int op, const void* a, void* out);
void qotmir_index_get(const void* c, const void* idx, void* out);
void qotmir_index_set(const void* c, const void* idx, const void* val);
int qotmir_truthy(const void* v);
void qotmir_builtin(int bi, void* out, const void* args, int argc);
// 按内建名分派（builtins.toml 全量，编译期查名 + 运行期统一所有权/采纳语义）
int qotmir_builtin_exists(const char* name);
int qotmir_builtin_id(const char* name);  // -1 = 未命中；否则 kMirBuiltins 下标
int qotmir_builtin_raw(const char* name, void* out, const void* args, int argc);
int qotmir_builtin_raw_by_id(int id, void* out, const void* args, int argc);
void qotmir_builtin_by_name(const char* name, void* out, const void* args, int argc);
// 内建直连整数 id 分派（编译期查名固化为 id，运行期零字符串查找）
void qotmir_builtin_by_id(int id, void* out, const void* args, int argc);

// 执行深度守卫（QBE AOT 用户函数入口/返回；longjmp 展开后由 landing_after_enter 恢复）
void qotmir_depth_enter(void);
void qotmir_depth_leave(void);
// qotmir_try_enter 前/后调用：保存与恢复回调/调用深度
void qotmir_landing_prepare(void* landing);
void qotmir_landing_after_enter(void* landing, int hit);

// ---- 类型守卫（specialize / 循环版本化）：无副作用，返回 V16 运行时 tag 是否等于期望 ----
int qotmir_guard_tag(const void* v, int tag);

// ---- any <-> typed 显式转换（与 qotrt_to_* 同口径：非法输入报 [2000] 并退出 3）----
long long qotmir_to_i64(const void* v);
double qotmir_to_f64(const void* v);
int qotmir_to_bool(const void* v);

// ---- 可鉴符标量 checked 运算（溢出/除零与 qotrt_fail_native_* 同文案同退出码）----
int qotmir_add_i32(int a, int b);
int qotmir_sub_i32(int a, int b);
int qotmir_mul_i32(int a, int b);
int qotmir_rem_i32(int a, int b);
int qotmir_div_i32(int a, int b);
unsigned qotmir_add_u32(unsigned a, unsigned b);
unsigned qotmir_sub_u32(unsigned a, unsigned b);
unsigned qotmir_mul_u32(unsigned a, unsigned b);
unsigned qotmir_rem_u32(unsigned a, unsigned b);
long long qotmir_add_i64(long long a, long long b);
long long qotmir_sub_i64(long long a, long long b);
long long qotmir_mul_i64(long long a, long long b);
long long qotmir_rem_i64(long long a, long long b);
long long qotmir_div_i64(long long a, long long b);
unsigned long long qotmir_add_u64(unsigned long long a, unsigned long long b);
unsigned long long qotmir_sub_u64(unsigned long long a, unsigned long long b);
unsigned long long qotmir_mul_u64(unsigned long long a, unsigned long long b);
unsigned long long qotmir_rem_u64(unsigned long long a, unsigned long long b);
int qotmir_idiv_i32(int a, int b);
long long qotmir_idiv_i64(long long a, long long b);
unsigned qotmir_idiv_u32(unsigned a, unsigned b);
unsigned long long qotmir_idiv_u64(unsigned long long a, unsigned long long b);
int qotmir_imod_i32(int a, int b);
long long qotmir_imod_i64(long long a, long long b);
unsigned qotmir_imod_u32(unsigned a, unsigned b);
unsigned long long qotmir_imod_u64(unsigned long long a, unsigned long long b);

// 运行时确定性中止（[2000] + 退出码 3）。
void qotmir_trap_overflow(const char* op);
void qotmir_trap_divzero(const char* op);
void qotmir_unreachable(void);
double qotmir_pow_f64(double a, double b);

// ---- 所有权运行时钩子（Round 3：真实 RC + 侵入式分代 cycle GC，见 mir_heap.h）----
// 单线程非原子引用计数；托管对象见 qotmir_heap_*，旧 qotrt_* 内部临时对象
// 视为 immortal 不回收（不改变既有 qotrt_* 语义）。
void qotmir_retain(void* v);
void qotmir_release(void* v);
void qotmir_drop(void* v);
void qotmir_trace(void* v);
void qotmir_arena_push(void);
void qotmir_arena_reset(void);

// ---- 异常着陆（设计 §5.1/§8.1：沿用 qot_sjmp/qot_ljmp + qotrt_thrown 通道）----
// words[0..8]：rip/rsp/rbp/rbx/r12-r15/prev（qot_ljmp 按 QrtJmpBuf 恢复）；
// words[9..11]：回调深度/调用深度/unwind 标记；
// words[12..33]：Win64 额外 callee-saved RDI/RSI/XMM6-15（第 9 轮修复 longjmp
// 返回后 Win64 callee-saved 被抛出方覆盖导致的崩溃）；words[34]：Win64 调用方
// 返回地址（恢复桩还原寄存器后跳回）。共 35 words = 280B。
typedef struct QotMirLanding {
    void* words[35];
} QotMirLanding;
// 汇编实现：保存 RIP/RSP/callee-saved 到 landing，正常返回 0，qot_ljmp 恢复后返回 1；
// 不标 returns_twice（保留全部 callee-saved，调用方无需特殊重加载；退栈由 TryLeave 完成）。
int qotmir_try_enter(QotMirLanding* landing);
void qotmir_try_leave(QotMirLanding* landing);
void qotmir_throw(const void* v16);            // noreturn
void qotmir_rethrow(void);                     // noreturn，转发当前异常
void qotmir_thrown_get(void* out_v16);

// ---- Round 5：对象模型/闭包/显式 Env 运行时支持（直译器与 QBE 共用）----
// 类元数据注册（编译器或生成程序在 main 开头调用）：foff 长度 nfids（全局字段号
// 索引），mfns 长度 nmids（全局方法号索引，值为 MIR FuncId 或 -1）。
void qotmir_register_class(int32_t tid, const char* name, int32_t nfields,
                           int32_t nfids, const int32_t* foff,
                           int32_t nmids, const int32_t* mfns);
// 解释器模式钩子：动态调用/方法/协议统一走 MIR 直译器；未设置钩子时（AOT exe）
// 走 qot_clo_fns[] 里的 QBE 包装函数。
typedef void (*QotMirInvokeHook)(void* ctx, int32_t fnIndex, void* retV16,
                                 const void* argsV16, int32_t argc, void* envRaw);
void qotmir_set_invoke_hook(QotMirInvokeHook hook, void* ctx);

// 根全局 Env 句柄（AOT 入口包装/解释器入口创建；无捕获顶层函数与包装函数共用）。
void qotmir_root_env_create(void* outV16, int32_t nslots);
void qotmir_root_env_retain(void* outV16);
void qotmir_root_env_clear(void);

// QBE 包装函数（QotCloFn ABI）辅助：按目标函数绑定元数据把 raw args 拷成
// 目标 MIR 形参槽（每个动态实参 retain 一份给 callee）。
void qotmir_arg_copy_retain(void* outV16, const void* argsV16, int32_t argc,
                            int32_t idx, int32_t missingKind);
void qotmir_pack_rest(void* outV16, const void* argsV16, int32_t start,
                      int32_t argc);
void qotmir_env_from_raw_retain(void* outV16, void* rawEnv);

#ifdef __cplusplus
}
#endif
