/*
 * QBE 1.3 embeddable library API (QOT vendor patch).
 *
 * 与 CLI 共用同一条编译流水线（qbe_lib.c 中的 qbe_emit_function），
 * 输入为内存中的 QBE IL 文本，输出为目标汇编文本。
 * 失败路径不调用 exit()/abort()：err()/die() 经 qbe_lib_errv() longjmp 回入口。
 */
#ifndef QBE_LIB_H
#define QBE_LIB_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Compile QBE IL source `src` (`len` bytes) for `target`
 * (e.g. "amd64_win", "amd64_sysv", "amd64_apple", "arm64", "arm64_apple",
 * "rv64"). On success returns 0; *out_asm receives a malloc'ed NUL-terminated
 * assembly string (release with qbe_free) and *out_len its byte length.
 * On failure returns non-zero and writes a diagnostic into errbuf (if non-null).
 * Single-threaded; do not call concurrently.
 */
int qbe_compile_mem(const char *src, size_t len, const char *target,
                    char **out_asm, size_t *out_len,
                    char *errbuf, size_t errcap);

void qbe_free(void *p);

/* Last diagnostic produced by a failed qbe_compile_mem (or ""). */
const char *qbe_last_error(void);

/* Diagnostics: count of live PHeap allocations still tracked by the library.
 * Returns 0 after every successful or failed qbe_compile_mem. */
size_t qbe_pheap_live_count(void);

#ifdef __cplusplus
}
#endif

#endif
