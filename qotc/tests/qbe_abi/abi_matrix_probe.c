/* Win64 / SysV ABI full-matrix probe driver (shared by both targets).
 *
 * Every cell invokes QBE-compiled functions from abi_matrix.ssa, checks the
 * result against a pure-C mirror of the same computation, and prints an
 * ABI-independent line "CELL <name> <hex> OK|FAIL".  The stdout of the
 * amd64_win and amd64_sysv builds must match byte-for-byte.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>

typedef unsigned long long u64;
typedef unsigned int u32;

/* ---- QBE-generated functions (abi_matrix.ssa) ---- */
extern u64 va_int6(u64 n, ...);
extern double va_dbl6(u64 n, ...);
extern double va_mixed(u64 a, double b, ...);
extern u64 va_caller(void);
extern u64 va_int12(u64 n, ...);
extern double va_dbl10(u64 n, ...);

typedef struct { u32 v[1]; } S4;
typedef struct { u32 v[2]; } S8;
typedef struct { u32 v[3]; } S12;
typedef struct { u32 v[4]; } S16;
typedef struct { u32 v[6]; } S24;
typedef struct { unsigned char v[64]; } S64;

extern S4 ret_s4(u32 seed);
extern S8 ret_s8(u32 seed);
extern S12 ret_s12(u32 seed);
extern S16 ret_s16(u32 seed);
extern S24 ret_s24(u32 seed);
extern S64 ret_s64(u32 seed);
extern S24 ret_sret_args(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f);
extern u64 consume_c_struct(void);

extern u64 qbe_call_c_args(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g, u64 h);
extern u64 qbe_mix10(u64 a, double b, u64 c, double d, u64 e,
                     double f, u64 g, double h, u64 i, u64 j);
extern u64 qbe_add5(u64 a, u64 b, u64 c, u64 d, u64 e);
extern u64 qbe_nested_leaf(u64 y);
extern u64 qbe_nested(u64 x);

/* hand-written asm caller: probes shadow space / home / canary */
extern void probe_shadow_call(void *fn, const u64 *args, u64 *out);

/* ---- C helpers called from QBE ---- */
u64 c_vasum(u64 n, ...) {
    va_list ap; u64 s = 0; u64 i;
    va_start(ap, n);
    for (i = 0; i < n; i++) {
        if (i % 2 == 0) s += va_arg(ap, u64);
        else {
            double d = va_arg(ap, double);
            s += (u64)(d * 4.0);
        }
    }
    va_end(ap);
    return s;
}

u64 c_sum8(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g, u64 h) {
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8;
}

u64 c_mix10(u64 a, double b, u64 c, double d, u64 e,
            double f, u64 g, double h, u64 i, u64 j) {
    return (a + c + e + g + i + j)
         + (u64)((b + d + f + h) * 4.0);
}

S24 c_make_s24(void) {
    S24 s = {{101u, 202u, 303u, 404u, 505u, 606u}};
    return s;
}

S4 c_make_s4(void) {
    S4 s = {{77u}};
    return s;
}

u64 c_nested_mid(u64 x) {
    u64 y = x * 3 + 1;
    return qbe_nested_leaf(y) ^ (x + 7);
}

/* ---- FNV-1a over struct bytes (ABI-independent checksum) ---- */
static u64 fnv_bytes(const void *p, size_t n) {
    const unsigned char *b = (const unsigned char *)p;
    u64 h = 1469598103934665603ULL;
    size_t i;
    for (i = 0; i < n; i++) {
        h ^= (u64)b[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static u64 d_bits(double d) {
    u64 v;
    memcpy(&v, &d, 8);
    return v;
}

static int cells = 0, failed = 0;

static void report(const char *name, u64 got, u64 expect) {
    cells++;
    if (got == expect) {
        printf("CELL %s 0x%016llx OK\n", name, got);
    } else {
        failed++;
        printf("CELL %s 0x%016llx FAIL expect=0x%016llx\n", name, got, expect);
    }
}

/* ---- Win64 / SysV assembly caller for shadow-space boundary cell ---- */
#if defined(_WIN32)
__asm__(
".text\n"
".globl probe_shadow_call\n"
"probe_shadow_call:\n"
"\tpushq %rbp\n"
"\tmovq %rsp, %rbp\n"
"\tsubq $80, %rsp\n"
"\tmovq %rcx, 64(%rsp)\n"      /* fn  */
"\tmovq %rdx, 48(%rsp)\n"      /* args */
"\tmovq %r8, 56(%rsp)\n"       /* out  */
"\tmovq $0x5A5A5A5A5A5A5A5A, %rax\n"
"\tmovq %rax, 0(%rsp)\n"
"\tmovq %rax, 8(%rsp)\n"
"\tmovq %rax, 16(%rsp)\n"
"\tmovq %rax, 24(%rsp)\n"
"\tmovq $0x1122334455667788, %rax\n"
"\tmovq %rax, 40(%rsp)\n"      /* canary after 32B shadow + 8B arg5 */
"\tmovq 48(%rsp), %rax\n"
"\tmovq 32(%rax), %r10\n"
"\tmovq %r10, 32(%rsp)\n"      /* 5th stack argument */
"\tmovq 0(%rax), %rcx\n"
"\tmovq 8(%rax), %rdx\n"
"\tmovq 16(%rax), %r8\n"
"\tmovq 24(%rax), %r9\n"
"\tmovq 64(%rsp), %rax\n"
"\tcall *%rax\n"
"\tmovq 56(%rsp), %r10\n"
"\tmovq %rax, 0(%r10)\n"       /* out[0] = return value */
"\tmovq 48(%rsp), %r11\n"      /* args */
"\tmovl $1, %eax\n"
"\tmovq 32(%rsp), %r9\n\tcmpq 32(%r11), %r9\n\tjne 1f\n"
"\tjmp 2f\n"
"1:\txorl %eax, %eax\n"
"2:\tmovq %rax, 8(%r10)\n"     /* out[1] = 5th stack arg intact (shadow did not overrun) */
"\tmovq $0x1122334455667788, %r9\n"
"\tcmpq 40(%rsp), %r9\n\tjne 3f\n"
"\tleaq -80(%rbp), %r9\n\tcmpq %r9, %rsp\n\tjne 3f\n"
"\tmovl $1, %eax\n\tjmp 4f\n"
"3:\txorl %eax, %eax\n"
"4:\tmovq %rax, 16(%r10)\n"    /* out[2] = canary + rsp balance */
"\tleave\n"
"\tret\n"
);
#else
__asm__(
".text\n"
".globl probe_shadow_call\n"
"probe_shadow_call:\n"
"\tpushq %rbp\n"
"\tmovq %rsp, %rbp\n"
"\tsubq $80, %rsp\n"
"\tmovq %rdi, 64(%rsp)\n"      /* fn  */
"\tmovq %rsi, 48(%rsp)\n"      /* args */
"\tmovq %rdx, 56(%rsp)\n"      /* out  */
"\tmovq $0x5A5A5A5A5A5A5A5A, %rax\n"
"\tmovq %rax, 0(%rsp)\n"
"\tmovq %rax, 8(%rsp)\n"
"\tmovq %rax, 16(%rsp)\n"
"\tmovq %rax, 24(%rsp)\n"
"\tmovq $0x1122334455667788, %rax\n"
"\tmovq %rax, 40(%rsp)\n"
"\tmovq 48(%rsp), %r11\n"
"\tmovq 0(%r11), %rdi\n"
"\tmovq 8(%r11), %rsi\n"
"\tmovq 16(%r11), %rdx\n"
"\tmovq 24(%r11), %rcx\n"
"\tmovq 32(%r11), %r8\n"
"\tmovq 64(%rsp), %rax\n"
"\tcall *%rax\n"
"\tmovq 56(%rsp), %r10\n"
"\tmovq %rax, 0(%r10)\n"
"\tmovq $0x5A5A5A5A5A5A5A5A, %r9\n"
"\tmovl $1, %eax\n"
"\tcmpq 0(%rsp), %r9\n\tjne 1f\n"
"\tcmpq 8(%rsp), %r9\n\tjne 1f\n"
"\tcmpq 16(%rsp), %r9\n\tjne 1f\n"
"\tcmpq 24(%rsp), %r9\n\tjne 1f\n"
"\tjmp 2f\n"
"1:\txorl %eax, %eax\n"
"2:\tmovq %rax, 8(%r10)\n"     /* out[1] = 32B guard intact (SysV has no home) */
"\tmovq $0x1122334455667788, %r9\n"
"\tcmpq 40(%rsp), %r9\n\tjne 3f\n"
"\tleaq -80(%rbp), %r9\n\tcmpq %r9, %rsp\n\tjne 3f\n"
"\tmovl $1, %eax\n\tjmp 4f\n"
"3:\txorl %eax, %eax\n"
"4:\tmovq %rax, 16(%r10)\n"
"\tleave\n"
"\tret\n"
);
#endif

int main(void) {
    /* ---- V01: varargs int6 ---- */
    {
        u64 a[6] = {1000003ULL, 2000005ULL, 3000007ULL, 4000011ULL, 5000013ULL, 6000017ULL};
        u64 w[6] = {3, 5, 7, 11, 13, 17}, exp = 6, i;
        for (i = 0; i < 6; i++) exp += a[i] * w[i];
        report("V01_INT6", va_int6(6, a[0], a[1], a[2], a[3], a[4], a[5]), exp);
    }
    /* ---- V02: varargs dbl6 ---- */
    {
        double a[6] = {0.25, 1.5, 2.75, -4.125, 8.5, -16.75};
        double exp = a[0] + a[1] + a[2] + a[3] + a[4] + a[5];
        report("V02_DBL6", d_bits(va_dbl6(6, a[0], a[1], a[2], a[3], a[4], a[5])), d_bits(exp));
    }
    /* ---- V03: varargs mixed fixed(l,d) + variadic(l,d,l,d,l) ---- */
    {
        u64 a = 1234567ULL, v0 = 11ULL, v2 = 29ULL, v4 = 47ULL;
        double b = 0.5, v1 = 1.25, v3 = -2.75;
        double exp = (double)(a + v0 + v2 + v4) + (b + v1 + v3);
        report("V03_MIXED", d_bits(va_mixed(a, b, v0, v1, v2, v3, v4)), d_bits(exp));
    }
    /* ---- V04: QBE as varargs caller ---- */
    report("V04_QBE_CALLER", va_caller(),
           c_vasum(4, 100ULL, 2.5, 200ULL, 3.75)
         + c_vasum(6, 7ULL, 1.25, 8ULL, 2.5, 9ULL, 4.75, 10ULL));
    /* ---- V05: varargs int12 ---- */
    {
        u64 a[12] = {1001, 1002, 1003, 1004, 1005, 1006,
                     1007, 1008, 1009, 1010, 1011, 1012};
        u64 w[12] = {3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41};
        u64 exp = 12, i;
        for (i = 0; i < 12; i++) exp += a[i] * w[i];
        report("V05_INT12", va_int12(12, a[0], a[1], a[2], a[3], a[4], a[5],
                                    a[6], a[7], a[8], a[9], a[10], a[11]), exp);
    }
    /* ---- V06: varargs dbl10 ---- */
    {
        double a[10] = {0.25, 0.5, 1.25, -2.5, 3.75,
                        -4.125, 8.5, -16.75, 32.25, -64.5};
        double exp = a[0] + a[1] + a[2] + a[3] + a[4]
                   + a[5] + a[6] + a[7] + a[8] + a[9] + 10.0;
        report("V06_DBL10", d_bits(va_dbl10(10, a[0], a[1], a[2], a[3], a[4],
                                           a[5], a[6], a[7], a[8], a[9])), d_bits(exp));
    }

    /* ---- S01..S07: aggregate return ---- */
    {
        u32 seed = 0x12345u;
        S4 got = ret_s4(seed), e4 = {{seed + 17u}};
        report("S01_S4", fnv_bytes(&got, sizeof e4), fnv_bytes(&e4, sizeof e4));
    }
    {
        u32 seed = 0x23456u;
        S8 got = ret_s8(seed), e8 = {{seed + 11u, seed + 29u}};
        report("S02_S8", fnv_bytes(&got, sizeof e8), fnv_bytes(&e8, sizeof e8));
    }
    {
        u32 seed = 0x34567u;
        S12 got = ret_s12(seed), e12 = {{seed + 3u, seed + 7u, seed + 13u}};
        report("S03_S12", fnv_bytes(&got, sizeof e12), fnv_bytes(&e12, sizeof e12));
    }
    {
        u32 seed = 0x45678u;
        S16 got = ret_s16(seed), e16 = {{seed + 5u, seed + 9u, seed + 19u, seed + 37u}};
        report("S04_S16", fnv_bytes(&got, sizeof e16), fnv_bytes(&e16, sizeof e16));
    }
    {
        u32 seed = 0x56789u;
        S24 got = ret_s24(seed), e24 = {{seed + 2u, seed + 4u, seed + 8u, seed + 16u, seed + 32u, seed + 64u}};
        report("S05_S24", fnv_bytes(&got, sizeof e24), fnv_bytes(&e24, sizeof e24));
    }
    {
        u32 seed = 0x6789au, i;
        S64 got = ret_s64(seed), e64;
        for (i = 0; i < 64; i++) e64.v[i] = (unsigned char)(seed + i);
        report("S06_S64", fnv_bytes(&got, sizeof e64), fnv_bytes(&e64, sizeof e64));
    }
    {
        u32 a = 7, b = 11, c = 13, d = 17, e = 19, f = 23, i;
        u32 base = a + b * 3u + c * 5u + d * 7u + e * 11u + f * 13u;
        S24 got = ret_sret_args(a, b, c, d, e, f), exp;
        for (i = 0; i < 6; i++) exp.v[i] = base + (i + 1) * 17u;
        report("S07_SRET_ARGS", fnv_bytes(&got, sizeof exp), fnv_bytes(&exp, sizeof exp));
    }
    /* ---- S08: QBE consumes C-returned structs ---- */
    report("S08_C_TO_QBE", consume_c_struct(),
           101ULL + 202ULL * 5 + 303ULL * 7 + 404ULL * 9
         + 505ULL * 11 + 606ULL * 13 + 77ULL);
    /* ---- H01: 8 integer args QBE -> C ---- */
    {
        u64 a[8] = {101, 202, 303, 404, 505, 606, 707, 808}, exp = 0, i;
        for (i = 0; i < 8; i++) exp += a[i] * (i + 1);
        report("H01_CALL8", qbe_call_c_args(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]), exp);
    }
    /* ---- H02: 10 mixed args QBE -> C ---- */
    {
        u64 a = 1001, c = 1002, e = 1003, g = 1004, i = 1005, j = 1006;
        double b = 1.25, d = 2.5, f = -3.75, h = 4.5;
        u64 exp = (a + c + e + g + i + j) + (u64)((b + d + f + h) * 4.0);
        report("H02_MIX10", qbe_mix10(a, b, c, d, e, f, g, h, i, j), exp);
    }
    /* ---- H03: C asm caller -> QBE shadow space / home / canary ---- */
    {
        u64 args[5] = {0x100001ULL, 0x200002ULL, 0x300003ULL, 0x400004ULL, 0x500005ULL};
        u64 out[3] = {0, 0, 0};
        probe_shadow_call((void *)&qbe_add5, args, out);
        report("H03_SHADOW_RET", out[0], args[0] + args[1] + args[2] + args[3] + args[4]);
        report("H03_SHADOW_GUARD", (out[1] << 1) | out[2], 3ULL);
    }
    /* ---- H04: nested QBE -> C -> QBE -> C chain ---- */
    {
        u64 x = 12345ULL;
        u64 y = x * 3 + 1;
        u64 exp = (c_sum8(y, 11, 22, 33, 44, 55, 66, 77) + y) ^ (x + 7);
        report("H04_NESTED", qbe_nested(x), exp);
    }

    printf("ABI_MATRIX %d PASS %d FAIL\n", cells - failed, failed);
    printf("RESULT: %s\n", failed == 0 ? "ALL PASS" : "FAILURES");
    return failed == 0 ? 0 : 1;
}
