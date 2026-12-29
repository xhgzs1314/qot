// QOT-MIR 托管堆实现：RC 头 + 侵入式分代 cycle GC（设计 §5）。
//
// 与 qot_aot_runtime.h 的对象布局逐位一致，底层复用其 qotrt_xalloc/xfree
// size-class 池（qotrt.lib 以 extern "C" 导出，同一池，跨 qotrt_* 扩容安全）。
// 单线程、非原子 uint32_t 引用计数；无 tracing GC、无 STW 全堆扫描。
#include "qot/mir_heap.h"
#include "qot/mir_rt.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern "C" {
void* qotrt_xalloc(size_t n);
void qotrt_xfree(void* p, size_t n);
}

namespace {

// ---- 与 qot_aot_runtime.h 逐位一致的 V16 与堆对象定义 ----
enum QotType : uint8_t {
    VT_NONE = 0, VT_NULL = 1, VT_BOOL = 2, VT_NUM = 3, VT_STR = 4,
    VT_ARR = 5, VT_DICT = 6, VT_CLOSURE = 7, VT_ERR = 8, VT_ENV = 9,
    VT_OBJ = 10, VT_INT = 11,
};

struct V16 {
    uint8_t t;
    uint8_t pad[7];
    union { double d; long long i; void* p; } u;
};
static_assert(sizeof(V16) == 16, "V16 layout");

extern "C" void qotrt_index_set(V16* c, V16* idx, V16* val);

struct QStr {
    int32_t len;
    int32_t cap;
    char* s;
    mutable uint64_t hash;
    uint8_t shared;
};
struct QArr {
    int32_t len;
    int32_t cap;
    V16* a;
};
struct QDictSlot {
    uint64_t h;
    uint32_t klen;
    uint32_t inl;
    union { char* ext; char inl[8]; } k;
    V16 v;
};
struct QDict {
    int32_t size;
    int32_t cap;
    int32_t mask;
    int32_t grow_at;
    QDictSlot* slots;
};
struct QEnv {
    int32_t n;
    QEnv* parent;
    V16 a[1];
};
struct QClosure {
    int32_t fn;
    QEnv* env;
};
struct QErr {
    V16 payload;
};
struct QObj {
    int32_t tid;
    V16 a[1];
};

inline bool isHeapTag(uint8_t t) {
    return t >= VT_STR && t <= VT_OBJ;
}

// ---- 侵入式 RC 头（每个托管对象分配块前 64 字节）----
constexpr uint32_t QMIR_HEAP_MAGIC = 0x514D4852u;  // "QMHR"

struct HeapHdr {
    uint32_t magic;
    uint32_t rc;           // 单线程非原子引用计数
    uint32_t gen;          // 0=年轻代, 1=老年代
    uint32_t gc_refs;      // CPython update_refs/subtract_refs 暂存
    uint32_t alloc_size;   // 主块字节数（qotrt_xfree 精确尺寸）
    uint32_t extra_size;   // 独立子缓冲字节数（arr.a / dict.slots）
    uint32_t nfields;      // QObj/QEnv 柔性尾元素数
    uint8_t  tag;          // QotMirTag
    uint8_t  immortal;     // 1=immortal（短串/常量），无 RC/不回收
    uint8_t  registered;   // 1=在侵入式 GC 链上
    uint8_t  collecting;   // 1=本次 GC 已判定不可达，禁止二次 destroy
    uint8_t  reserved[3];
    uint64_t seq;          // 分配序号（显式 scope 回滚用）
    HeapHdr* prev;
    HeapHdr* next;
};
static_assert(sizeof(HeapHdr) == 64, "HeapHdr must be 64 bytes (16B aligned)");

inline void* payloadOf(HeapHdr* h) { return reinterpret_cast<char*>(h) + sizeof(HeapHdr); }
inline HeapHdr* hdrOf(void* obj) { return reinterpret_cast<HeapHdr*>(reinterpret_cast<char*>(obj) - sizeof(HeapHdr)); }
// 安全判定：未托管对象（qotrt_* 内部构造的 arena-free 块）的 -64 字节可能落在
// 未映射页边界（Linux 实测 SIGSEGV），不能靠直接读 magic 猜测；用存活托管集合
// O(1) 查表，未命中即未托管。
// 开放寻址扁平哈希：避免 std::unordered_set 每对象的堆节点与指针追逐
// （perf 实测 gzip 热点 ~35% 集中在此）。
struct ManagedSet {
    std::vector<HeapHdr*> slots;
    size_t count = 0;

    static size_t hashPtr(HeapHdr* p) {
        uintptr_t x = reinterpret_cast<uintptr_t>(p) >> 4;
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdULL;
        x ^= x >> 33;
        return static_cast<size_t>(x);
    }
    void insertRaw(HeapHdr* h) {
        const size_t mask = slots.size() - 1;
        size_t i = hashPtr(h) & mask;
        while (slots[i]) i = (i + 1) & mask;
        slots[i] = h;
    }
    void grow() {
        std::vector<HeapHdr*> old = std::move(slots);
        slots.assign(old.empty() ? 1024 : old.size() * 2, nullptr);
        for (HeapHdr* h : old)
            if (h) insertRaw(h);
    }
    void insert(HeapHdr* h) {
        if (count + 1 >= slots.size() * 3 / 4) grow();
        insertRaw(h);
        ++count;
    }
    bool contains(HeapHdr* h) const {
        if (slots.empty()) return false;
        const size_t mask = slots.size() - 1;
        size_t i = hashPtr(h) & mask;
        while (slots[i]) {
            if (slots[i] == h) return true;
            i = (i + 1) & mask;
        }
        return false;
    }
    void erase(HeapHdr* h) {
        if (slots.empty()) return;
        const size_t mask = slots.size() - 1;
        size_t i = hashPtr(h) & mask;
        while (slots[i]) {
            if (slots[i] == h) {
                size_t j = (i + 1) & mask;
                while (slots[j]) {
                    const size_t k = hashPtr(slots[j]) & mask;
                    // 仅当空洞 i 位于该元素从 home k 出发的探测序列中（比 j 更靠前）时前移
                    if (((i - k) & mask) < ((j - k) & mask)) {
                        slots[i] = slots[j];
                        i = j;
                    }
                    j = (j + 1) & mask;
                }
                slots[i] = nullptr;
                --count;
                return;
            }
            i = (i + 1) & mask;
        }
    }
};
ManagedSet g_managed;

// 1 字符与空串静态驻留（与 qotrt_char_intern 同律：immortal + shared=1，零分配、
// 零 ManagedSet 查询）。QStr 位于 CharImmortal 的固定偏移；hdrOfOrNull 以
// 范围 + 2 的幂步长（128B）位掩码 O(1) 识别（第 10 轮：免 64 位取模）；
// 空串放在 index 256（同一数组）。不可变 1 字符串在读路径多槽共享在语言层不可观测。
struct alignas(128) CharImmortal {
    HeapHdr hdr;
    QStr q;
    char buf[2];
    char pad[30];
};
static_assert(sizeof(CharImmortal) == 128, "CharImmortal stride must be 128 (pow2)");
static CharImmortal g_char_imm[257];
constexpr uintptr_t kCharImmOff = offsetof(CharImmortal, q);
constexpr uintptr_t kCharImmStride = sizeof(CharImmortal);
static bool g_char_imm_ready = false;

static void initImmortalChars() {
    if (g_char_imm_ready) return;
    g_char_imm_ready = true;
    auto init = [](CharImmortal* ci, int32_t len, unsigned char ch) {
        HeapHdr* h = &ci->hdr;
        std::memset(h, 0, sizeof(HeapHdr));
        h->magic = QMIR_HEAP_MAGIC;
        h->rc = 1;
        h->tag = VT_STR;
        h->immortal = 1;
        h->registered = 0;
        QStr* q = &ci->q;
        q->len = len;
        q->cap = len;
        q->hash = 0;
        q->shared = 1;
        ci->buf[0] = static_cast<char>(ch);
        ci->buf[1] = 0;
        q->s = ci->buf;
    };
    for (int i = 0; i < 256; ++i)
        init(&g_char_imm[static_cast<size_t>(i)], 1, static_cast<unsigned char>(i));
    init(&g_char_imm[256], 0, 0);
}

// 2 字符字节对驻留（第 10 轮）：_gz_hex2 等短串拼接每字节都产生不同的 2 字符
// 串；按 (c0,c1) 直接索引惰性驻留（immortal，零分配、零 RC/GC 成本，行按需
// 分配 2KB）。字符串不可变，驻留与新建在语言层不可观测。
static QStr** g_pair_imm[256] = {};
static QStr* internPair(unsigned char c0, unsigned char c1);

// 直接映射hdr缓存：命中只需 1 次数组读（替代哈希乘加 + 探测），
// 冲突/未命中回退精确 ManagedSet；unlink 时同步失效。
constexpr size_t kHdrCacheSize = 8192;
HeapHdr* g_hdr_cache[kHdrCacheSize] = {};
inline size_t hdrCacheIdx(HeapHdr* h) {
    return (reinterpret_cast<uintptr_t>(h) >> 4) & (kHdrCacheSize - 1);
}
inline HeapHdr* hdrOfOrNull(void* obj) {
    if (!obj) return nullptr;
    const uintptr_t p = reinterpret_cast<uintptr_t>(obj);
    const uintptr_t base = reinterpret_cast<uintptr_t>(g_char_imm) + kCharImmOff;
    if (p >= base) {
        const uintptr_t d = p - base;
        if ((d & (kCharImmStride - 1)) == 0 && d < kCharImmStride * 257)
            return &g_char_imm[d / kCharImmStride].hdr;
    }
    HeapHdr* h = hdrOf(obj);
    const size_t ci = hdrCacheIdx(h);
    if (g_hdr_cache[ci] == h) return h;
    HeapHdr* found = g_managed.contains(h) ? h : nullptr;
    g_hdr_cache[ci] = found;
    return found;
}
inline V16 makeV16(uint8_t tag, void* p) {
    V16 v;
    v.t = tag;
    std::memset(v.pad, 0, sizeof(v.pad));
    v.u.p = p;
    return v;
}
inline void setV16(V16* out, uint8_t tag, void* p) { *out = makeV16(tag, p); }

HeapHdr* g_head = nullptr;
size_t g_live = 0;
size_t g_allocs_since_gc = 0;
size_t g_gc_collections = 0;
uint64_t g_seq = 0;

struct ScopeMark { uint64_t seq; };
std::vector<ScopeMark> g_scopes;
// 托管字典借用的键 QStr（>8B 键由 qotrt_slot_setkey 借用指针）：
// 由字典持有其 RC，字典销毁时统一释放，避免键缓冲悬垂。
std::unordered_map<HeapHdr*, std::vector<V16>> g_dict_keys;

void link(HeapHdr* h) {
    h->reserved[0] = 1;  // 在侵入式 GC 链上
    h->prev = nullptr;
    h->next = g_head;
    if (g_head) g_head->prev = h;
    g_head = h;
    g_managed.insert(h);
    g_hdr_cache[hdrCacheIdx(h)] = h;
    ++g_live;
    ++g_allocs_since_gc;
}

void unlink(HeapHdr* h) {
    if (h->reserved[0]) {
        if (h->prev) h->prev->next = h->next;
        else g_head = h->next;
        if (h->next) h->next->prev = h->prev;
    }
    h->prev = h->next = nullptr;
    h->reserved[0] = 0;
    h->registered = 0;
    g_managed.erase(h);
    if (g_hdr_cache[hdrCacheIdx(h)] == h) g_hdr_cache[hdrCacheIdx(h)] = nullptr;
    --g_live;
}

void destroy(HeapHdr* h);

void releaseRaw(void* p) {
    HeapHdr* h = hdrOfOrNull(p);
    if (!h || !h->registered || h->immortal || h->collecting) return;
    if (h->rc > 0) --h->rc;
    if (h->rc == 0) destroy(h);
}

void releaseV16(const V16& v) {
    if (isHeapTag(v.t)) releaseRaw(v.u.p);
}

void destroy(HeapHdr* h) {
    if (!h->registered) return;
    unlink(h);
    void* obj = payloadOf(h);
    switch (h->tag) {
        case VT_STR: {
            QStr* q = static_cast<QStr*>(obj);
            // qotrt_str_ipappend 增长会把 q->s 换成独立 xalloc 缓冲；
            // 初建时 q->s == (char*)(q+1)。旧缓冲按不变式不释放。
            if (q->s && q->s != reinterpret_cast<char*>(q + 1))
                qotrt_xfree(q->s, static_cast<size_t>(q->cap) + 1);
            break;
        }
        case VT_ARR: {
            QArr* a = static_cast<QArr*>(obj);
            if (a->a) {
                for (int32_t i = 0; i < a->len && i < a->cap; ++i)
                    releaseV16(a->a[i]);
                qotrt_xfree(a->a, sizeof(V16) * static_cast<size_t>(a->cap));
            }
            break;
        }
        case VT_DICT: {
            QDict* d = static_cast<QDict*>(obj);
            if (d->slots) {
                for (int32_t i = 0; i < d->cap; ++i)
                    if (d->slots[i].h >= 2) releaseV16(d->slots[i].v);
                qotrt_xfree(d->slots, sizeof(QDictSlot) * static_cast<size_t>(d->cap));
            }
            auto kit = g_dict_keys.find(h);
            if (kit != g_dict_keys.end()) {
                for (const V16& k : kit->second) releaseV16(k);
                g_dict_keys.erase(kit);
            }
            break;
        }
        case VT_OBJ: {
            QObj* o = static_cast<QObj*>(obj);
            for (uint32_t i = 0; i < h->nfields; ++i) releaseV16(o->a[i]);
            break;
        }
        case VT_ENV: {
            QEnv* e = static_cast<QEnv*>(obj);
            if (e->parent) releaseRaw(e->parent);
            for (int32_t i = 0; i < e->n; ++i) releaseV16(e->a[i]);
            break;
        }
        case VT_CLOSURE: {
            QClosure* c = static_cast<QClosure*>(obj);
            if (c->env) releaseRaw(c->env);
            break;
        }
        case VT_ERR: {
            QErr* e = static_cast<QErr*>(obj);
            releaseV16(e->payload);
            break;
        }
        default: break;
    }
    qotrt_xfree(h, h->alloc_size);
}

void maybeCollect();

void* allocManaged(uint8_t tag, size_t payload_size, uint32_t nfields,
                   uint32_t extra_size, uint8_t immortal = 0,
                   bool link_gc = true) {
    const uint32_t total = static_cast<uint32_t>(sizeof(HeapHdr) + payload_size);
    void* blk = qotrt_xalloc(total);
    HeapHdr* h = static_cast<HeapHdr*>(blk);
    h->magic = QMIR_HEAP_MAGIC;
    h->rc = 1;  // 创建者持有一份所有权
    h->gen = 0;
    h->gc_refs = 0;
    h->alloc_size = total;
    h->extra_size = extra_size;
    h->nfields = nfields;
    h->tag = tag;
    h->immortal = immortal;
    h->registered = immortal ? 0 : 1;  // immortal 不入 GC 链，计数恒不回收
    h->collecting = 0;
    h->reserved[0] = 0;
    h->prev = h->next = nullptr;
    h->seq = ++g_seq;
    // 对象必须在入链触发 GC 前可安全遍历：先清零负载（否则复用堆块里的旧
    // len/cap/指针会被 collectGens 当成字段，Linux ASLR 下实测间歇 SIGSEGV）。
    void* payload = payloadOf(h);
    std::memset(payload, 0, payload_size);
    if (!immortal) {
        if (link_gc) {
            link(h);
            maybeCollect();
        } else {
            // 不可变字符串无子引用，不可能成环：只登记托管集合/RC，不入
            // GC 链也不触发全链扫描；所在容器成环回收时经 releaseV16 释放。
            g_managed.insert(h);
            g_hdr_cache[hdrCacheIdx(h)] = h;
            ++g_live;
        }
    } else {
        g_managed.insert(h);  // immortal 也登记托管指针集合（不入 GC 链）
    }
    return payload;
}

static QStr* internPair(unsigned char c0, unsigned char c1) {
    QStr** row = g_pair_imm[c0];
    if (!row) {
        row = static_cast<QStr**>(qotrt_xalloc(256 * sizeof(QStr*)));
        std::memset(row, 0, 256 * sizeof(QStr*));
        g_pair_imm[c0] = row;
    }
    QStr* q = row[c1];
    if (q) return q;
    q = static_cast<QStr*>(allocManaged(VT_STR, sizeof(QStr) + 3, 0, 0, 1 /* immortal */));
    q->len = 2;
    q->cap = 2;
    q->hash = 0;
    q->shared = 1;
    q->s = reinterpret_cast<char*>(q + 1);
    q->s[0] = static_cast<char>(c0);
    q->s[1] = static_cast<char>(c1);
    q->s[2] = 0;
    g_hdr_cache[hdrCacheIdx(hdrOf(q))] = hdrOf(q);
    row[c1] = q;
    return q;
}

template <class Fn>
void forEachChild(HeapHdr* h, Fn&& fn) {
    void* obj = payloadOf(h);
    switch (h->tag) {
        case VT_ARR: {
            QArr* a = static_cast<QArr*>(obj);
            if (a->a)
                for (int32_t i = 0; i < a->len && i < a->cap; ++i)
                    if (isHeapTag(a->a[i].t)) fn(hdrOfOrNull(a->a[i].u.p));
            break;
        }
        case VT_DICT: {
            QDict* d = static_cast<QDict*>(obj);
            if (d->slots)
                for (int32_t i = 0; i < d->cap; ++i)
                    if (d->slots[i].h >= 2 && isHeapTag(d->slots[i].v.t))
                        fn(hdrOfOrNull(d->slots[i].v.u.p));
            auto kit = g_dict_keys.find(h);
            if (kit != g_dict_keys.end())
                for (const V16& k : kit->second)
                    if (isHeapTag(k.t)) fn(hdrOfOrNull(k.u.p));
            break;
        }
        case VT_OBJ: {
            QObj* o = static_cast<QObj*>(obj);
            for (uint32_t i = 0; i < h->nfields; ++i)
                if (isHeapTag(o->a[i].t)) fn(hdrOfOrNull(o->a[i].u.p));
            break;
        }
        case VT_ENV: {
            QEnv* e = static_cast<QEnv*>(obj);
            if (e->parent) fn(hdrOfOrNull(e->parent));
            for (int32_t i = 0; i < e->n; ++i)
                if (isHeapTag(e->a[i].t)) fn(hdrOfOrNull(e->a[i].u.p));
            break;
        }
        case VT_CLOSURE: {
            QClosure* c = static_cast<QClosure*>(obj);
            if (c->env) fn(hdrOfOrNull(c->env));
            break;
        }
        case VT_ERR: {
            QErr* e = static_cast<QErr*>(obj);
            if (isHeapTag(e->payload.t)) fn(hdrOfOrNull(e->payload.u.p));
            break;
        }
        default: break;
    }
}

// CPython gc.c: update_refs -> subtract_refs -> move_unreachable 的等价实现
// （以 gc_refs>0 为外部根，沿孩子边传播可达性；不可达者即环/孤立环）。
// young_only=true 时仅回收 gen==0，老年代视为根并晋升幸存年轻代。
void collectGens(bool young_only) {
    ++g_gc_collections;
    g_allocs_since_gc = 0;

    // 1. update_refs
    for (HeapHdr* h = g_head; h; h = h->next) {
        h->gc_refs = h->immortal ? 1 : h->rc;
    }
    // 2. subtract_refs（所有代都参与，保证外部根计数精确）
    for (HeapHdr* h = g_head; h; h = h->next) {
        forEachChild(h, [](HeapHdr* c) {
            if (c && c->registered && !c->immortal && c->gc_refs > 0) --c->gc_refs;
        });
    }
    if (young_only) {
        for (HeapHdr* h = g_head; h; h = h->next) {
            if (h->gen >= 1 || h->immortal) h->gc_refs = 1;  // 老年代作根
        }
    }

    // 3. move_unreachable：从外部根出发传播可达性
    std::vector<HeapHdr*> gray;
    for (HeapHdr* h = g_head; h; h = h->next) {
        if (h->gc_refs > 0) {
            h->gc_refs = 1;
            gray.push_back(h);
        } else {
            h->gc_refs = 0;
        }
    }
    while (!gray.empty()) {
        HeapHdr* h = gray.back();
        gray.pop_back();
        forEachChild(h, [&](HeapHdr* c) {
            if (c && c->registered && c->gc_refs == 0) {
                c->gc_refs = 1;
                gray.push_back(c);
            }
        });
    }

    // 4. 判定不可达 → 标记 collecting 并逐个 destroy；幸存年轻代晋升
    std::vector<HeapHdr*> dead;
    for (HeapHdr* h = g_head; h; h = h->next) {
        if (h->gc_refs == 0) h->collecting = 1;
        else if (young_only && h->gen == 0 && !h->immortal) h->gen = 1;
    }
    for (HeapHdr* h = g_head; h;) {
        HeapHdr* next = h->next;
        if (h->collecting) dead.push_back(h);
        h = next;
    }
    for (HeapHdr* h : dead) {
        h->rc = 0;
        destroy(h);
    }
}

void maybeCollect() {
    // 摊还 O(1)：净分配数达到存活对象规模且超过下限才触发最年轻代；
    // 每 8 次年轻代收集做一次全代收集，回收老年代环。
    if (g_allocs_since_gc < 256 || g_live < 128) return;
    if (g_allocs_since_gc >= g_live) {
        collectGens((g_gc_collections % 8) != 7);
    }
}

}  // namespace

extern "C" {

// ---- 常量串内容驻留（设计 §5：immortal 常量串）----
// QBE 每个字面量在同函数每次调用都执行 qotmir_const_str；按内容驻留后
// 同串只分配一次（immortal/shared=1），命中为纯哈希查找 + 16B 写回。
struct ConstStrEntry {
    uint64_t hash;
    int32_t len;
    char* key;
    V16 val;
};
struct ConstStrTable {
    std::vector<ConstStrEntry> slots;
    size_t count = 0;

    static uint64_t hashBytes(const char* s, size_t n) {
        uint64_t h = 14695981039346656037ULL;
        for (size_t i = 0; i < n; ++i) {
            h ^= static_cast<unsigned char>(s[i]);
            h *= 1099511628211ULL;
        }
        return h;
    }
    void grow() {
        std::vector<ConstStrEntry> old = std::move(slots);
        slots.assign(old.empty() ? 256 : old.size() * 2, ConstStrEntry{0, 0, nullptr, V16{}});
        for (const auto& e : old) {
            if (!e.key) continue;
            size_t i = static_cast<size_t>(e.hash) & (slots.size() - 1);
            while (slots[i].key) i = (i + 1) & (slots.size() - 1);
            slots[i] = e;
        }
    }
    bool find(const char* s, int32_t len, uint64_t h, V16* out) {
        if (slots.empty()) return false;
        const size_t mask = slots.size() - 1;
        size_t i = static_cast<size_t>(h) & mask;
        while (slots[i].key) {
            if (slots[i].hash == h && slots[i].len == len &&
                std::memcmp(slots[i].key, s, static_cast<size_t>(len)) == 0) {
                *out = slots[i].val;
                return true;
            }
            i = (i + 1) & mask;
        }
        return false;
    }
    void add(const char* s, int32_t len, uint64_t h, const V16& v) {
        if (count + 1 >= slots.size() * 3 / 4) grow();
        char* key = static_cast<char*>(qotrt_xalloc(static_cast<size_t>(len) + 1));
        std::memcpy(key, s, static_cast<size_t>(len));
        key[len] = 0;
        const size_t mask = slots.size() - 1;
        size_t i = static_cast<size_t>(h) & mask;
        while (slots[i].key) i = (i + 1) & mask;
        slots[i] = ConstStrEntry{h, len, key, v};
        ++count;
    }
};
static ConstStrTable g_const_strs;

static const char* g_last_const_ptr = nullptr;
static int32_t g_last_const_len = -1;
static V16 g_last_const_val;

void qotmir_heap_const_str(void* out, const char* s, long long len) {
    int32_t n = len > 0 ? static_cast<int32_t>(len) : 0;
    if (n > 0x7FFFFFF0) n = 0x7FFFFFF0;
    const char* data = s ? s : "";
    // 1 项指针 + 内容校验快路径：QBE 字面量符号地址固定，连续调用同一字面量
    // 时免去 FNV 哈希与开放寻址探测（内容比对保证直译器临时串也绝对安全）。
    if (data == g_last_const_ptr && n == g_last_const_len) {
        const QStr* q = static_cast<const QStr*>(g_last_const_val.u.p);
        if (n == 0 || std::memcmp(data, q->s, static_cast<size_t>(n)) == 0) {
            *static_cast<V16*>(out) = g_last_const_val;
            return;
        }
    }
    const uint64_t h = ConstStrTable::hashBytes(data, static_cast<size_t>(n));
    V16 cached;
    if (g_const_strs.find(data, n, h, &cached)) {
        *static_cast<V16*>(out) = cached;
        return;
    }
    if (n <= 2) {
        initImmortalChars();
        QStr* q = n == 0 ? &g_char_imm[256].q
                : n == 1 ? &g_char_imm[static_cast<unsigned char>(data[0])].q
                         : internPair(static_cast<unsigned char>(data[0]),
                                      static_cast<unsigned char>(data[1]));
        setV16(static_cast<V16*>(out), VT_STR, q);
        return;
    }
    QStr* q = static_cast<QStr*>(allocManaged(VT_STR, sizeof(QStr) + static_cast<size_t>(n) + 1,
                                              0, 0, 1 /* immortal */));
    q->len = n;
    q->cap = n;
    q->hash = 0;
    q->shared = 1;
    q->s = reinterpret_cast<char*>(q + 1);
    std::memcpy(q->s, data, static_cast<size_t>(n));
    q->s[n] = 0;
    V16 v;
    setV16(&v, VT_STR, q);
    *static_cast<V16*>(out) = v;
    g_const_strs.add(data, n, h, v);
    g_last_const_ptr = data;
    g_last_const_len = n;
    g_last_const_val = v;
}

void qotmir_heap_str(void* out, const char* s, long long len) {
    int32_t n = len > 0 ? static_cast<int32_t>(len) : 0;
    if (n > 0x7FFFFFF0) n = 0x7FFFFFF0;
    if (n <= 2) {
        initImmortalChars();
        const char* d = s ? s : "";
        QStr* q = n == 0 ? &g_char_imm[256].q
                : n == 1 ? &g_char_imm[static_cast<unsigned char>(d[0])].q
                         : internPair(static_cast<unsigned char>(d[0]),
                                      static_cast<unsigned char>(d[1]));
        setV16(static_cast<V16*>(out), VT_STR, q);
        return;
    }
    QStr* q = static_cast<QStr*>(allocManaged(VT_STR, sizeof(QStr) + static_cast<size_t>(n) + 1,
                                              0, 0, 0, false));
    q->len = n;
    q->cap = n;
    q->hash = 0;
    q->shared = 0;
    q->s = reinterpret_cast<char*>(q + 1);
    std::memcpy(q->s, s ? s : "", static_cast<size_t>(n));
    q->s[n] = 0;
    setV16(static_cast<V16*>(out), VT_STR, q);
}

void qotmir_heap_strcat(void* out, const void* l_v16, const void* r_v16) {
    const V16* lv = static_cast<const V16*>(l_v16);
    const V16* rv = static_cast<const V16*>(r_v16);
    const QStr* a = static_cast<const QStr*>(lv->u.p);
    const QStr* b = static_cast<const QStr*>(rv->u.p);
    if (a->len == 1 && b->len == 1) {
        initImmortalChars();
        QStr* q = internPair(static_cast<unsigned char>(a->s[0]),
                             static_cast<unsigned char>(b->s[0]));
        setV16(static_cast<V16*>(out), VT_STR, q);
        return;
    }
    const int64_t n64 = static_cast<int64_t>(a->len) + static_cast<int64_t>(b->len);
    if (n64 < 0 || n64 > 0x7FFFFFF0LL) {
        qotmir_heap_str(out, "", 0);
        return;
    }
    const int32_t n = static_cast<int32_t>(n64);
    QStr* q = static_cast<QStr*>(allocManaged(VT_STR, sizeof(QStr) + static_cast<size_t>(n) + 1,
                                              0, 0, 0, false));
    q->len = n;
    q->cap = n;
    q->hash = 0;
    q->shared = 0;
    q->s = reinterpret_cast<char*>(q + 1);
    if (a->len > 0) std::memcpy(q->s, a->s, static_cast<size_t>(a->len));
    if (b->len > 0) std::memcpy(q->s + a->len, b->s, static_cast<size_t>(b->len));
    q->s[n] = 0;
    setV16(static_cast<V16*>(out), VT_STR, q);
}

void qotmir_heap_arr(void* out, int32_t cap) {
    int32_t c = cap > 4 ? cap : 4;
    QArr* a = static_cast<QArr*>(allocManaged(VT_ARR, sizeof(QArr), 0,
                                              sizeof(V16) * static_cast<uint32_t>(c)));
    a->a = static_cast<V16*>(qotrt_xalloc(sizeof(V16) * static_cast<size_t>(c)));
    for (int32_t i = 0; i < c; ++i) {
        a->a[i].t = VT_NONE;
        a->a[i].u.p = nullptr;
    }
    a->len = 0;
    a->cap = c;
    setV16(static_cast<V16*>(out), VT_ARR, a);
}

void qotmir_heap_dict(void* out) {
    QDict* d = static_cast<QDict*>(allocManaged(VT_DICT, sizeof(QDict), 0,
                                                sizeof(QDictSlot) * 8));
    d->size = 0;
    d->cap = 8;
    d->mask = 7;
    d->grow_at = 8 * 5 / 8 - 1;
    d->slots = static_cast<QDictSlot*>(qotrt_xalloc(sizeof(QDictSlot) * 8));
    for (int32_t i = 0; i < 8; ++i) d->slots[i].h = 0;
    setV16(static_cast<V16*>(out), VT_DICT, d);
}

void qotmir_heap_obj(void* out, int32_t tid, int32_t nfields) {
    uint32_t n = nfields > 0 ? static_cast<uint32_t>(nfields) : 0;
    QObj* o = static_cast<QObj*>(allocManaged(VT_OBJ,
                                              sizeof(QObj) + (n > 0 ? (n - 1) * sizeof(V16) : 0),
                                              n, 0));
    o->tid = tid;
    for (uint32_t i = 0; i < n; ++i) {
        o->a[i].t = VT_NONE;
        o->a[i].u.p = nullptr;
    }
    setV16(static_cast<V16*>(out), VT_OBJ, o);
}

void qotmir_heap_env(void* out, int32_t n, void* parent) {
    int32_t cnt = n > 0 ? n : 0;
    QEnv* e = static_cast<QEnv*>(allocManaged(VT_ENV,
                                              sizeof(QEnv) + (cnt > 0 ? (size_t)(cnt - 1) * sizeof(V16) : 0),
                                              static_cast<uint32_t>(cnt), 0));
    e->n = cnt;
    e->parent = static_cast<QEnv*>(parent);
    if (e->parent) {
        HeapHdr* ph = hdrOfOrNull(e->parent);
        if (ph && ph->registered && !ph->immortal) ++ph->rc;
    }
    for (int32_t i = 0; i < cnt; ++i) {
        e->a[i].t = VT_NONE;
        e->a[i].u.p = nullptr;
    }
    setV16(static_cast<V16*>(out), VT_ENV, e);
}

void qotmir_heap_closure(void* out, int32_t fn, void* env) {
    QClosure* c = static_cast<QClosure*>(allocManaged(VT_CLOSURE, sizeof(QClosure), 0, 0));
    c->fn = fn;
    c->env = static_cast<QEnv*>(env);
    if (c->env) {
        HeapHdr* eh = hdrOfOrNull(c->env);
        if (eh && eh->registered && !eh->immortal) ++eh->rc;
    }
    setV16(static_cast<V16*>(out), VT_CLOSURE, c);
}

void qotmir_heap_err(void* out, const void* payload) {
    QErr* e = static_cast<QErr*>(allocManaged(VT_ERR, sizeof(QErr), 0, 0));
    e->payload = payload ? *static_cast<const V16*>(payload) : V16{};
    if (isHeapTag(e->payload.t)) {
        HeapHdr* ch = hdrOfOrNull(e->payload.u.p);
        if (ch && ch->registered && !ch->immortal) ++ch->rc;
    }
    setV16(static_cast<V16*>(out), VT_ERR, e);
}

void qotmir_heap_arr_set(void* arr_v16, int32_t index, const void* val_v16) {
    V16* dv = static_cast<V16*>(arr_v16);
    if (!dv || dv->t != VT_ARR || index < 0 || !val_v16) return;
    QArr* a = static_cast<QArr*>(dv->u.p);
    HeapHdr* h = hdrOfOrNull(a);
    if (!h || !h->registered) return;
    if (index >= a->cap) {
        int32_t nc = a->cap;
        while (nc <= index) nc *= 2;
        V16* na = static_cast<V16*>(qotrt_xalloc(sizeof(V16) * static_cast<size_t>(nc)));
        for (int32_t i = 0; i < a->len; ++i) na[i] = a->a[i];
        qotrt_xfree(a->a, sizeof(V16) * static_cast<size_t>(a->cap));
        a->a = na;
        a->cap = nc;
    }
    for (int32_t i = a->len; i <= index; ++i) {
        a->a[i].t = VT_NONE;
        a->a[i].u.p = nullptr;
    }
    if (index >= a->len) a->len = index + 1;
    V16 old = a->a[index];
    a->a[index] = *static_cast<const V16*>(val_v16);  // 所有权转移入容器
    releaseV16(old);
}

void qotmir_heap_arr_push(void* arr_v16, const void* val_v16) {
    V16* dv = static_cast<V16*>(arr_v16);
    if (!dv || dv->t != VT_ARR || !dv->u.p || !val_v16) return;
    QArr* a = static_cast<QArr*>(dv->u.p);
    HeapHdr* h = hdrOfOrNull(a);
    if (!h || !h->registered) return;
    V16 val = *static_cast<const V16*>(val_v16);
    if (isHeapTag(val.t) && !hdrOfOrNull(val.u.p)) qotmir_heap_adopt(&val);
    if (a->len >= a->cap) {
        int32_t nc = a->cap > 0 ? a->cap * 2 : 4;
        V16* na = static_cast<V16*>(qotrt_xalloc(sizeof(V16) * static_cast<size_t>(nc)));
        if (a->len > 0)
            std::memcpy(na, a->a, sizeof(V16) * static_cast<size_t>(a->len));
        qotrt_xfree(a->a, sizeof(V16) * static_cast<size_t>(a->cap));
        a->a = na;
        a->cap = nc;
    }
    a->a[a->len++] = val;  // 所有权转入容器
}

void qotmir_heap_dict_set(void* dict_v16, const void* key_v16, const void* val_v16) {
    V16* dv = static_cast<V16*>(dict_v16);
    const V16* k = static_cast<const V16*>(key_v16);
    const V16* val = static_cast<const V16*>(val_v16);
    if (!dv || dv->t != VT_DICT || !k || k->t != VT_STR || !val) return;
    QDict* d = static_cast<QDict*>(dv->u.p);
    HeapHdr* h = hdrOfOrNull(d);
    if (!h || !h->registered) return;
    // 记录并持有键 QStr（调用方已为实参插入 Retain，callee 拥有此引用；
    // qotrt_slot_setkey 对 >8B 键借用其缓冲）
    g_dict_keys[h].push_back(*k);
    qotrt_index_set(dv, const_cast<V16*>(k), const_cast<V16*>(val));  // 所有权转移入容器
}

int qotmir_heap_adopt(void* v16) {
    if (!v16) return 0;
    V16* v = static_cast<V16*>(v16);
    if (!isHeapTag(v->t)) return 0;
    if (hdrOfOrNull(v->u.p)) return 0;  // 已托管
    V16 old = *v;
    if (old.t == VT_STR) {
        QStr* q = static_cast<QStr*>(old.u.p);
        qotmir_heap_str(v, q->s, q->len);
        return 1;
    }
    if (old.t == VT_ARR) {
        QArr* a = static_cast<QArr*>(old.u.p);
        qotmir_heap_arr(v, a->len);
        for (int32_t i = 0; i < a->len; ++i) {
            V16 elem = a->a[i];
            qotmir_retain(&elem);
            qotmir_heap_arr_set(v, i, &elem);
        }
        return 1;
    }
    if (old.t == VT_DICT) {
        QDict* d = static_cast<QDict*>(old.u.p);
        qotmir_heap_dict(v);
        for (int32_t i = 0; i < d->cap; ++i) {
            if (d->slots[i].h < 2) continue;
            // 键为借用字节串（内联或外部），包装成托管 QStr
            V16 kv;
            qotmir_heap_str(&kv, d->slots[i].inl ? d->slots[i].k.inl
                                                 : d->slots[i].k.ext,
                            static_cast<long long>(d->slots[i].klen));
            V16 val = d->slots[i].v;
            qotmir_retain(&val);
            qotmir_heap_dict_set(v, &kv, &val);  // kv/val 所有权转入字典
        }
        return 1;
    }
    return 0;  // 其余类型暂不采纳（immortal 兜底）
}

// ---- ownership_elaborate 的运行期指令实现 ----
void qotmir_retain(void* v) {
    if (!v) return;
    V16* x = static_cast<V16*>(v);
    if (!isHeapTag(x->t)) return;
    HeapHdr* h = hdrOfOrNull(x->u.p);
    if (h && h->registered && !h->immortal) ++h->rc;
}

void qotmir_release(void* v) {
    if (!v) return;
    V16* x = static_cast<V16*>(v);
    if (!isHeapTag(x->t)) return;
    releaseRaw(x->u.p);
}

void qotmir_drop(void* v) { qotmir_release(v); }

void qotmir_trace(void* v) {
    // 本堆在分配时即登记入侵入式 GC 链；Trace 仅校验并确保年轻代标记。
    if (!v) return;
    V16* x = static_cast<V16*>(v);
    if (!isHeapTag(x->t)) return;
    HeapHdr* h = hdrOfOrNull(x->u.p);
    if (h && h->registered) h->gen = 0;
}

void qotmir_arena_push(void) { g_scopes.push_back(ScopeMark{g_seq}); }

void qotmir_arena_reset(void) {
    if (g_scopes.empty()) return;
    const uint64_t mark = g_scopes.back().seq;
    g_scopes.pop_back();
    std::vector<HeapHdr*> dying;
    for (HeapHdr* h : g_managed.slots)
        if (h && h->seq > mark && !h->immortal) dying.push_back(h);
    for (HeapHdr* h : dying) {
        h->rc = 0;
        destroy(h);
    }
}

int qotmir_heap_is_managed(const void* v16) {
    if (!v16) return 0;
    const V16* x = static_cast<const V16*>(v16);
    if (!isHeapTag(x->t)) return 0;
    return hdrOfOrNull(x->u.p) != nullptr ? 1 : 0;
}

uint32_t qotmir_heap_refcount(const void* v16) {
    if (!v16) return 0;
    const V16* x = static_cast<const V16*>(v16);
    if (!isHeapTag(x->t)) return 0;
    HeapHdr* h = hdrOfOrNull(x->u.p);
    return h ? h->rc : 0;
}

size_t qotmir_heap_live_count(void) { return g_live; }
size_t qotmir_heap_gc_collections(void) { return g_gc_collections; }

void qotmir_heap_collect(void) {
    // 先做一次年轻代（晋升幸存者），再做全代，确保老年代环也被回收。
    collectGens(true);
    collectGens(false);
}

}  // extern "C"
