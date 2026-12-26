// QOT-MIR 托管堆：侵入式 RC 头 + 分代 cycle GC（编译期 ownership_elaborate 的运行期侧）。
//
// 设计 §5：动态域 Any 堆对象在编译期插入 Retain/Release/Trace；运行期由本堆
// 提供单线程非原子 uint32_t 引用计数、归零递归释放与侵入式分代循环回收，
// 底层复用既有 qotrt_xalloc/xfree size-class 池（同一池，故 qotrt_* 的
// 数组扩容/字典 rehash 可与托管块安全互操作）。
//
// 托管对象 = [HeapHdr][QStr/QArr/QDict/QObj/QEnv/QClosure/QErr + 柔性尾部]，
// 所有 V16 字段布局与 qot_aot_runtime.h 逐位一致，因此 qotrt_arith/index_*/
// output/builtins 可直接读取托管对象。
// 由旧 qotrt_* 内部临时构造且未经本堆的对象视为 immortal（不回收），见进度文档边界。
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 托管构造器：把带 RC 头的对象写入 *out（16 字节 V16）。
void qotmir_heap_str(void* out, const char* s, long long len);
void qotmir_heap_arr(void* out, int32_t cap);
void qotmir_heap_dict(void* out);
void qotmir_heap_obj(void* out, int32_t tid, int32_t nfields);
void qotmir_heap_env(void* out, int32_t n, void* parent);
void qotmir_heap_closure(void* out, int32_t fn, void* env);
void qotmir_heap_err(void* out, const void* payload);

// 容器写入：容器取得 key/value 的托管所有权（调用方传入的已是 callee 自有引用）。
void qotmir_heap_arr_set(void* arr_v16, int32_t index, const void* val_v16);
void qotmir_heap_dict_set(void* dict_v16, const void* key_v16, const void* val_v16);

// 采纳由旧 qotrt_* 内部构造的未托管对象：拷贝进托管堆并就地替换 *v16 为
// 自有引用（原未托管块仍按 arena-free 由池持有，不重复释放）。
// 返回 1 表示已采纳，0 表示标量或已托管。
int qotmir_heap_adopt(void* v16);

// 诊断/测试接口。
int qotmir_heap_is_managed(const void* v16);
uint32_t qotmir_heap_refcount(const void* v16);
size_t qotmir_heap_live_count(void);
size_t qotmir_heap_gc_collections(void);
void qotmir_heap_collect(void);      // 强制全代循环回收（测试用）

#ifdef __cplusplus
}
#endif
