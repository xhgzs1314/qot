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
int qotmir_builtin_raw(const char* name, void* out, const void* args, int argc);
void qotmir_builtin_by_name(const char* name, void* out, const void* args, int argc);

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
// 与 qot_aot_runtime.h 的 QotrtLanding 逐位一致（8 个保存寄存器 + prev，共 72B）。
typedef struct QotMirLanding {
    void* words[9];
} QotMirLanding;
// 汇编实现：保存 RIP/RSP/callee-saved 到 landing，正常返回 0，qot_ljmp 恢复后返回 1；
// 不标 returns_twice（保留全部 callee-saved，调用方无需特殊重加载；退栈由 TryLeave 完成）。
int qotmir_try_enter(QotMirLanding* landing);
void qotmir_try_leave(QotMirLanding* landing);
void qotmir_throw(const void* v16);            // noreturn
void qotmir_rethrow(void);                     // noreturn，转发当前异常
void qotmir_thrown_get(void* out_v16);

#ifdef __cplusplus
}
#endif
