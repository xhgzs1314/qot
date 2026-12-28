// QOT-MIR 托管堆（RC + 侵入式分代 cycle GC）单元/压力测试。
// 链接 libqotmir_rt.a + qotrt.lib；struct 布局直接读 qot_aot_runtime.h 唯一真相。
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "qot/mir_heap.h"
#include "qot/mir_rt.h"
#include "qot_aot_runtime.h"

// qotrt.lib 期望生成程序侧提供这些全局量（本测试无类/无闭包分发表）。
QotCloFn qot_clo_fns[1] = {nullptr};
int qotrt_clo_count = 0;
QTypeDesc qotrt_types[1] = {};
int qotrt_ntypes = 0;

static int g_checks = 0;
static int g_fails = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_fails;                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
        }                                                                      \
    } while (0)

static V16* v16(void* p) { return reinterpret_cast<V16*>(p); }

static void test_rc_and_immortal() {
    V16 s, s2;
    qotmir_heap_str(&s, "hello world", 11);
    CHECK(qotmir_heap_is_managed(&s) == 1, "str managed");
    CHECK(qotmir_heap_refcount(&s) == 1, "str initial rc=1");
    CHECK(strcmp(static_cast<QStr*>(s.u.p)->s, "hello world") == 0, "str content");
    s2 = s;
    qotmir_retain(&s2);
    CHECK(qotmir_heap_refcount(&s) == 2, "retain rc=2");
    qotmir_release(&s2);
    CHECK(qotmir_heap_refcount(&s) == 1, "release rc=1");
    qotmir_release(&s);
    CHECK(qotmir_heap_live_count() == 0, "acyclic str reclaimed at rc=0");

    V16 c, c2;
    qotmir_heap_str(&c, "x", 1);
    CHECK(static_cast<QStr*>(c.u.p)->shared == 1, "1-char str immortal/shared");
    c2 = c;
    qotmir_retain(&c2);
    qotmir_release(&c2);
    qotmir_release(&c);
    CHECK(qotmir_heap_live_count() == 0, "immortal str not tracked as dead");
}

static void test_nested_containers() {
    V16 arr, inner, d, obj, env, clo, err, str;
    qotmir_heap_arr(&arr, 4);
    qotmir_heap_arr(&inner, 4);
    qotmir_heap_dict(&d);
    qotmir_heap_obj(&obj, 0, 2);
    qotmir_heap_env(&env, 1, nullptr);
    qotmir_heap_closure(&clo, 3, env.u.p);
    qotmir_heap_err(&err, &clo);
    qotmir_heap_str(&str, "payload", 7);

    // 构造：arr -> [inner, str, d, obj]；inner -> [env]；d["k"] -> str；obj.a[0] -> arr
    QArr* a = static_cast<QArr*>(arr.u.p);
    QArr* in = static_cast<QArr*>(inner.u.p);
    QDict* dd = static_cast<QDict*>(d.u.p);
    QObj* o = static_cast<QObj*>(obj.u.p);
    QEnv* e = static_cast<QEnv*>(env.u.p);
    a->a[0] = inner; qotmir_retain(&inner);
    a->a[1] = str;   qotmir_retain(&str);
    a->a[2] = d;     qotmir_retain(&d);
    a->a[3] = obj;   qotmir_retain(&obj);
    a->len = 4;
    in->a[0] = env;  qotmir_retain(&env);
    in->len = 1;
    dd->slots[0].h = 2;
    dd->slots[0].v = str;
    qotmir_retain(&str);
    dd->size = 1;
    o->a[0] = arr;   qotmir_retain(&arr);  // 形成 arr <-> obj 环的一部分
    o->a[1] = err;   qotmir_retain(&err);
    e->a[0] = clo;   qotmir_retain(&clo);  // env <-> closure 环的一部分
    err = err;       // err -> clo（已在 err 构造时 retain）

    CHECK(qotmir_heap_live_count() >= 8, "nested objects allocated");
    // 释放外部全部根；剩下 arr<->obj 与 env<->clo 两个环，需 GC 回收
    qotmir_release(&arr);
    qotmir_release(&inner);
    qotmir_release(&d);
    qotmir_release(&obj);
    qotmir_release(&env);
    qotmir_release(&clo);
    qotmir_release(&err);
    qotmir_release(&str);
    size_t before = qotmir_heap_live_count();
    CHECK(before > 0, "cycles survive pure RC");
    qotmir_heap_collect();
    CHECK(qotmir_heap_live_count() == 0, "cycle GC reclaims all cycles");
}

static void test_self_cycle_and_scope() {
    V16 a;
    qotmir_heap_arr(&a, 4);
    QArr* arr = static_cast<QArr*>(a.u.p);
    arr->a[0] = a;
    qotmir_retain(&a);
    arr->len = 1;
    qotmir_release(&a);
    CHECK(qotmir_heap_live_count() == 1, "self-cycle survives RC");
    qotmir_heap_collect();
    CHECK(qotmir_heap_live_count() == 0, "self-cycle collected");

    // 显式 scope：ArenaPush/Reset 释放 scope 内对象
    V16 outer, scoped;
    qotmir_heap_str(&outer, "outer", 5);
    qotmir_arena_push();
    qotmir_heap_str(&scoped, "scoped", 6);
    CHECK(qotmir_heap_live_count() == 2, "scope has 2 objects");
    qotmir_arena_reset();
    CHECK(qotmir_heap_live_count() == 1, "scope reset released scoped object");
    qotmir_release(&outer);
    CHECK(qotmir_heap_live_count() == 0, "all scope objects released");
}

#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
static size_t rss_bytes() {
    PROCESS_MEMORY_COUNTERS_EX pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
                             sizeof(pmc)))
        return pmc.PrivateUsage;
    return 0;
}
#else
static size_t rss_bytes() { return 0; }
#endif

static void test_soak() {
    const size_t rss0 = rss_bytes();
    for (int i = 0; i < 50000; ++i) {
        V16 a, s;
        qotmir_heap_arr(&a, 4);
        qotmir_heap_str(&s, "soak-string", 11);
        QArr* arr = static_cast<QArr*>(a.u.p);
        arr->a[0] = s;
        qotmir_retain(&s);
        arr->len = 1;
        qotmir_release(&s);
        qotmir_release(&a);
    }
    // 1 万个不可达环，依赖分代 GC 摊还回收
    for (int i = 0; i < 10000; ++i) {
        V16 a;
        qotmir_heap_arr(&a, 4);
        QArr* arr = static_cast<QArr*>(a.u.p);
        arr->a[0] = a;
        qotmir_retain(&a);
        arr->len = 1;
        qotmir_release(&a);
    }
    qotmir_heap_collect();
    CHECK(qotmir_heap_live_count() == 0, "soak leaves 0 live managed objects");
    const size_t rss1 = rss_bytes();
    // 5 万次分配 + 1 万环后私有字节增量应远小于 64MB（池内空闲表复用）
    const long long delta = static_cast<long long>(rss1) - static_cast<long long>(rss0);
    CHECK(delta < 64LL * 1024 * 1024, "soak RSS delta < 64MB");
    std::printf("soak: rss0=%zu rss1=%zu delta=%lld gc=%zu\n",
                rss0, rss1, delta, qotmir_heap_gc_collections());
}

int main() {
    test_rc_and_immortal();
    test_nested_containers();
    test_self_cycle_and_scope();
    test_soak();
    std::printf("== %d checks, %d failures ==\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
