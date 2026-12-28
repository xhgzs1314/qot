// N-03（P3d 收官）：构造性 SSA（块参数）+ 干涉图着色 + 槽合并（lir_ssa.py 逐条复刻）。
//
//   ssaRegalloc —— v 域（QOT_NO_SSA=1 关）
//   coalesceF   —— f 域 MOV_F 合并（QOT_NO_FCOAL=1 关；组头保护 = _mark_group_heads）
//
// 与 Python 的身份语义对齐（qotc/docs/施工日志 P3 第三轮定案）：
//   * `_src_op` 是 shared_ptr<LirInstr>（lir.h）：`id()` 去重 → `.get()` 指针；
//     synced_dst / src_orig_dst 的就地回写**真的写回共享对象**（cgen 兜底路径读它）；
//   * protected / param_copy 按「块坐标 (bid, k)」寻址——指令容器在插参数拷贝时
//     只做尾部 append，已有下标稳定（值类型容器上不能伪造指针身份）；
//   * 顺序敏感处全部照抄：idom 的**插入序**（compute_idom 返回 dict，children
//     按 dict 迭代序建表 → 决定 rename 的 DFS 序 → 决定 vid 编号 → 影响着色
//     平局）、use_vals 的首次插入序、block_seq 的处理序（_value_forms 的 MOV
//     单层传播依赖它）。std::map/std::set 只用于「Python 侧本来就 sorted/集合
//     语义」的位置。
#include "qotc/lir_passes.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "qotc/lir2.h"

namespace qotc {

namespace {

bool envOn(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr && std::strcmp(v, "1") == 0;
}

// 相位账本（QOT_DBG_SSA_TIME=1）：全局累加，进程退出时打印一次
//（逐次 fprintf 本身会污染测量——960 个小函数时尤其明显）。
struct SsaPhaseStats {
    double ms[2][16] = {};
    int nfn[2] = {};
    bool on = false;
    ~SsaPhaseStats() {
        if (!on) return;
        static const char* kNames[16] = {"from_v1",  "liveness", "params",   "rename",
                                         "intervals", "bldGraph", "coalesce", "coloring",
                                         "rewrite",   "to_v1",    "total",    "bg:walk",
                                         "bg:sort",   "bg:csr",   "", ""};
        for (int d = 0; d < 2; d++) {
            const char* dn = d == 0 ? "v" : "f";
            std::fprintf(stderr, "[ssa-sum:%s] nfn=%d", dn, nfn[d]);
            for (int k = 0; k < 16; k++) {
                if (ms[d][k] == 0.0) continue;
                std::fprintf(stderr, " %s=%.1f", kNames[k], ms[d][k]);
            }
            std::fprintf(stderr, "\n");
        }
    }
};
SsaPhaseStats g_ssaStats;
enum { PH_FROM = 0, PH_LIVE, PH_PARAMS, PH_RENAME, PH_INTERVALS, PH_BLD, PH_COALESCE,
       PH_COLOR, PH_REWRITE, PH_TOV1, PH_TOTAL, PH_BG_WALK, PH_BG_SORT, PH_BG_CSR };

std::string joinFirst5(const std::vector<std::string>& errs) {
    std::string out;
    const int n = std::min<int>(5, (int)errs.size());
    for (int k = 0; k < n; k++) {
        if (k) out += "; ";
        out += errs[(size_t)k];
    }
    return out;
}

// ---- 域「读取」操作数字段表（lir_ssa.py 的 _V_READ_* / _F_USE_* 同源）----
bool vReadA(uint8_t op) {
    return op == LIR_LOAD_F64 || op == LIR_MOV_V || op == LIR_BR_IF_NOT ||
           op == LIR_BR_IF || op == LIR_RET_V || op == LIR_UNARY_GEN ||
           op == LIR_THROW || op == LIR_FIELD_GET;
}
bool vReadAB(uint8_t op) { return op == LIR_ARITH_GEN || op == LIR_INDEX_GET; }
bool vReadABC(uint8_t op) { return op == LIR_INDEX_SET || op == LIR_FIELD_SET; }
bool vReadArgs(uint8_t op) {
    return op == LIR_CALL_USER || op == LIR_CALL_BUILTIN || op == LIR_CALL_MODULE ||
           op == LIR_MAKE_ARRAY || op == LIR_MAKE_DICT || op == LIR_GUARD_NUM ||
           op == LIR_GUARD_TYPE || op == LIR_CALL_OMETHOD;
}
bool vReadAArgs(uint8_t op) { return op == LIR_CALL_DYNAMIC; }
bool fUseA(uint8_t op) {
    return op == LIR_MOV_F || op == LIR_STORE_F64 || op == LIR_NEG_F ||
           op == LIR_BR_F || op == LIR_RET_F;
}
bool fUseAB(uint8_t op) { return op >= LIR_ADD_F && op <= LIR_CMP_F; }

// collect_use_fields 的字段寻址：f ∈ 'a'|'b'|'c'|'A'（A = args[k]）。
struct UseFieldRef {
    char f;
    int k;
    int32_t slot;
};

// 改写必须先收集后应用（并行重命名语义）。
std::vector<UseFieldRef> collectUseFields(const LirInstr& i, char domain) {
    std::vector<UseFieldRef> out;
    const uint8_t op = i.op;
    auto push = [&](char f, int k, int32_t s) {
        if (s >= 0) out.push_back({f, k, s});
    };
    if (domain == 'v') {
        if (vReadA(op)) {
            push('a', 0, i.a);
        } else if (vReadAB(op)) {
            push('a', 0, i.a);
            push('b', 0, i.b);
        } else if (vReadABC(op)) {
            push('a', 0, i.a);
            push('b', 0, i.b);
            push('c', 0, i.c);
        } else if (vReadAArgs(op)) {
            push('a', 0, i.a);
            for (size_t k = 0; k < i.args.size(); k++) push('A', (int)k, i.args[k]);
        } else if (vReadArgs(op)) {
            for (size_t k = 0; k < i.args.size(); k++) push('A', (int)k, i.args[k]);
        }
    } else {
        if (fUseA(op)) {
            push('a', 0, i.a);
        } else if (fUseAB(op)) {
            push('a', 0, i.a);
            push('b', 0, i.b);
        }
    }
    return out;
}

// 平铺映射版（每指令操作数 ≤ 数个，线性查找比 std::map 节点分配便宜一个量级）。
void applyUseFieldsFlat(LirInstr& i, const std::vector<UseFieldRef>& fields,
                        const std::vector<std::pair<int32_t, int32_t>>& mapping) {
    for (const UseFieldRef& uf : fields) {
        for (const auto& kv : mapping) {
            if (kv.first != uf.slot) continue;
            switch (uf.f) {
                case 'a': i.a = kv.second; break;
                case 'b': i.b = kv.second; break;
                case 'c': i.c = kv.second; break;
                default: i.args[(size_t)uf.k] = kv.second; break;
            }
            break;
        }
    }
}

std::pair<int, int> normPair(int a, int b) {
    return a <= b ? std::make_pair(a, b) : std::make_pair(b, a);
}

// Python compute_idom 返回 dict：entry 最先，其余按首次赋值序（更新原地）。
// children 按 dict 迭代序建表 → rename 的 DFS 序 → vid 编号。逐位复刻。
std::vector<std::pair<int, int>> computeIdomOrdered(Func2& f2) {
    const std::vector<int> order = f2.rpo();
    std::map<int, int> idx;
    for (size_t k = 0; k < order.size(); k++) idx[order[(size_t)k]] = (int)k;
    std::map<int, int> idom;
    std::vector<std::pair<int, int>> seq;
    idom[f2.entry] = f2.entry;
    seq.emplace_back(f2.entry, f2.entry);

    auto intersect = [&](int a, int b) {
        while (a != b) {
            while (idx[a] > idx[b]) a = idom[a];
            while (idx[b] > idx[a]) b = idom[b];
        }
        return a;
    };

    bool changed = true;
    while (changed) {
        changed = false;
        for (int bid : order) {
            if (bid == f2.entry) continue;
            bool have = false;
            int nw = -1;
            for (int p : f2.blocks[(size_t)bid].preds) {
                if (!idom.count(p)) continue;
                if (p == bid) continue;
                nw = have ? intersect(p, nw) : p;
                have = true;
            }
            if (have) {
                auto it = idom.find(bid);
                if (it == idom.end()) {
                    idom[bid] = nw;
                    seq.emplace_back(bid, nw);
                    changed = true;
                } else if (it->second != nw) {
                    it->second = nw;
                    changed = true;
                }
            }
        }
    }
    return seq;
}

// ================================================================ 引擎
enum SsaValKind : uint8_t { KIND_SSA = 0, KIND_CARRY = 1, KIND_ENTRY = 2, KIND_GLOBAL = 3 };

struct SsaVal {
    int vid = 0;
    int32_t slot = -1;  // 原槽号（诊断用）
    SsaValKind kind = KIND_SSA;
    int32_t start = -1;  // -1 = Python None
    int32_t end = -1;
    int color = -1;      // -1 = None
};

// 块序条目：rename 期的快照（指令指针 + 操作数值 + 各类预判）。
struct SeqEntry {
    LirInstr* i = nullptr;
    std::vector<std::pair<int32_t, SsaVal*>> useVals;  // 槽去重、首次插入序（dict 语义）
    SsaVal* defVal = nullptr;
    int32_t ppos = -1;  // 布局内程序点号（intervals 填，包络与 buildGraph 用）
    bool isParamCopy = false;
    int32_t paramSrc = -1;
    bool isProtected = false;  // f 域组头保护（v 域恒 false）
};

class DomainAlloc {
  public:
    DomainAlloc(LirFunction* f, char domain, const std::vector<LirConstVal>* pool,
                bool protectedGroups)
        : f_(f), domain_(domain), pool_(pool), protectedGroups_(protectedGroups),
          movOp_(domain == 'v' ? LIR_MOV_V : LIR_MOV_F) {}

    void run();

  private:
    // ---- 域判别 ----
    // 热路径无分配版 def/use（与 slotOps 同表，switch 直查；G-2 完备性
    // 仍以 slot_ops 为唯一真相源——此处只展开，不改语义）。
    int32_t defSlot(const LirInstr& i) const {
        const uint8_t op = i.op;
        if (domain_ == 'v') {
            int32_t d = -1;
            switch (op) {
                case LIR_CONST_VAL: case LIR_STORE_F64: case LIR_MOV_V: case LIR_CMP_F:
                case LIR_ARITH_GEN: case LIR_UNARY_GEN: case LIR_CALL_USER:
                case LIR_CALL_BUILTIN: case LIR_CALL_MODULE: case LIR_CALL_DYNAMIC:
                case LIR_FIELD_GET: case LIR_CALL_OMETHOD: case LIR_INDEX_GET:
                case LIR_MAKE_ARRAY: case LIR_MAKE_DICT: case LIR_REQUIRE:
                case LIR_THROWVAL: case LIR_ENV_NEW: case LIR_MAKE_CLOSURE:
                    d = i.dst;
                    break;
                default:
                    return -1;
            }
            if (d >= 0 && !((uint32_t)d & LIR_GLOBAL_BIT)) return d;
            return -1;
        }
        switch (op) {
            case LIR_CONST_F64: case LIR_LOAD_F64: case LIR_MOV_F: case LIR_NEG_F:
                return i.dst;
            default:
                if (op >= LIR_ADD_F && op <= LIR_POW_F) return i.dst;
                return -1;  // CMP_F 的 dst 是 v 定义，f 域无 defF
        }
    }

    void useSlotsInto(const LirInstr& i, std::vector<int32_t>& out) const {
        out.clear();
        const uint8_t op = i.op;
        auto push = [&](int32_t s) {
            if (s >= 0) out.push_back(s);
        };
        if (domain_ == 'v') {
            switch (op) {
                case LIR_LOAD_F64: case LIR_MOV_V: case LIR_BR_IF_NOT: case LIR_BR_IF:
                case LIR_RET_V: case LIR_UNARY_GEN: case LIR_THROW: case LIR_FIELD_GET:
                    push(i.a);
                    break;
                case LIR_ARITH_GEN: case LIR_INDEX_GET:
                    push(i.a);
                    push(i.b);
                    break;
                case LIR_FIELD_SET:
                    push(i.a);
                    push(i.c);
                    break;
                case LIR_INDEX_SET:
                    push(i.a);
                    push(i.b);
                    push(i.c);
                    break;
                case LIR_CALL_DYNAMIC:
                    push(i.a);
                    for (int32_t s : i.args) push(s);
                    break;
                case LIR_CALL_USER: case LIR_CALL_BUILTIN: case LIR_CALL_MODULE:
                case LIR_MAKE_ARRAY: case LIR_MAKE_DICT: case LIR_CALL_OMETHOD:
                case LIR_GUARD_NUM: case LIR_GUARD_TYPE:
                    for (int32_t s : i.args) push(s);
                    break;
                case LIR_MAKE_CLOSURE:
                    push(i.a);
                    break;
                default:
                    break;
            }
        } else {
            switch (op) {
                case LIR_STORE_F64: case LIR_MOV_F: case LIR_NEG_F: case LIR_BR_F:
                case LIR_RET_F:
                    push(i.a);
                    break;
                case LIR_CMP_F:
                    push(i.a);
                    push(i.b);
                    break;
                default:
                    if (op >= LIR_ADD_F && op <= LIR_POW_F) {
                        push(i.a);
                        push(i.b);
                    }
                    break;
            }
        }
    }

    bool isDomainSlot(int32_t s) const {
        if (domain_ == 'v') return s >= 0 && !((uint32_t)s & LIR_GLOBAL_BIT);
        return s >= 0;
    }

    SsaVal* newVal(int32_t slot, SsaValKind kind) {
        SsaVal v;
        v.vid = (int)vals_.size();
        v.slot = slot;
        v.kind = kind;
        vals_.push_back(v);
        return &vals_.back();
    }

    std::vector<std::vector<int32_t>> blockLiveness();
    void markGroupHeads();
    void insertParams(const std::vector<std::vector<int32_t>>& liveIn);
    void rename(const std::vector<std::pair<int, int>>& idomSeq);
    void intervals();
    void buildGraph();
    std::vector<int8_t> valueForms();  // 1=num 0=nonnum
    int allocate();
    std::vector<uint8_t> findDeadDefs();
    int rewrite(int ncolors, int base);
    void rewriteDef(LirInstr* i, int color);

    LirFunction* f_;
    char domain_;  // 'v' | 'f'
    const std::vector<LirConstVal>* pool_;
    bool protectedGroups_;
    uint8_t movOp_;

    Func2 f2mem_;
    Func2* f2_ = &f2mem_;
    // deque：push_back 不失效引用——SsaVal* 指针被 fixed_/params_/blockSeq_/
    // srcSync_ 长期持有（vector 扩容会让它们全部悬垂，UB）。
    std::deque<SsaVal> vals_;
    std::set<int> reach_;
    std::set<int32_t> carry_;
    std::unordered_map<int32_t, SsaVal*> fixed_;
    std::map<std::pair<int, int>, SsaVal*> params_;  // (bid, slot) -> param val
    // (bid, k) -> (param val, src slot)。容器只尾部 append，坐标稳定。
    // (bid, k) → (param val, src slot)。按块 id 数组化（id 与 blocks 下标一致）：
    // 每指令一次 map 查找在 240 模块上是可见成本。
    std::vector<std::vector<std::pair<SsaVal*, int32_t>>> paramCopy_;
    std::map<int, std::vector<uint8_t>> protectedFlags_;  // 组头保护（f 域）
    std::vector<std::vector<SeqEntry>> blockSeq_;
    std::vector<uint8_t> seqDone_;
    std::vector<int> blockSeqOrder_;  // rename 处理序（DFS 先序 + 不可达尾部）
    std::vector<int> order_;          // _layout 布局序
    int32_t nPoints_ = 0;             // 布局内程序点总数
    // 活性集 = 升序去重向量（按块 id 索引；std::set 的等价，无节点分配）。
    std::vector<std::vector<int>> liveIn_, liveOut_;
    static void sortedInsert(std::vector<int>& v, int x) {
        auto it = std::lower_bound(v.begin(), v.end(), x);
        if (it == v.end() || *it != x) v.insert(it, x);
    }
    static void sortedErase(std::vector<int>& v, int x) {
        auto it = std::lower_bound(v.begin(), v.end(), x);
        if (it != v.end() && *it == x) v.erase(it);
    }
    // 干涉图 CSR（buildGraph 排序去重后平铺；邻接查询 adjacent() 二分）。
    std::vector<uint64_t> edgeKey_;  // (a<<32)|b 打包键（基数排序）
    std::vector<int32_t> adjStart_;
    std::vector<int32_t> adjFlat_;
    std::vector<std::pair<int, int>> copyRaw_;
    std::vector<int32_t> adjCopyStart_;
    std::vector<int32_t> adjCopyFlat_;
    bool adjacent(int a, int b) const;
    // 拷贝边也建 CSR：段内元素通常只有个位数（全局 15k 条时 14 次比较 → 1-2 次）。
    bool isCopyEdge(int a, int b) const {
        const std::pair<int, int> k = normPair(a, b);
        return std::binary_search(adjCopyFlat_.begin() + adjCopyStart_[(size_t)k.first],
                                  adjCopyFlat_.begin() + adjCopyStart_[(size_t)k.first + 1],
                                  k.second);
    }
    // _src_op 到达值快照（rename 期）：v 域指令 → (va, vb)。
    std::unordered_map<LirInstr*, std::pair<SsaVal*, SsaVal*>> srcSync_;
};

// 块级活性（升序去重向量，按块 id 索引）。
//   v 域 = lir2.compute_liveness 的等价（先 def 后 use：同指令 dst==a 时该读
//          不算向上暴露）；
//   f 域 = lir_ssa._f_slot_liveness 的等价（先 use 后 def——两侧口径本就不同，
//          不能统一）。
// 槽号本身不携带域信息——v5 与 f5 是两个东西，carry/参数判定必须基于
// 对应域操作数的向上暴露使用（bound_guard_num_to_str_loop 实证）。
std::vector<std::vector<int32_t>> DomainAlloc::blockLiveness() {
    const size_t nb = f2_->blocks.size();
    std::vector<std::vector<int32_t>> useSets(nb), defSets(nb), liveIn(nb), liveOut(nb);
    std::vector<int32_t> scratch;
    std::unordered_map<int32_t, int32_t> mark;  // slot → 块版本（向上暴露判定）
    mark.reserve(512);
    for (const Block& b : f2_->blocks) {
        std::vector<int32_t> u, d;
        const int32_t ver = b.id + 1;
        for (const LirInstr* ip : b.allInstrs()) {
            if (domain_ == 'v') {
                int32_t dv = 0;
                if (defVOf(*ip, &dv) && dv >= 0) {
                    d.push_back(dv);
                    mark[dv] = ver;
                }
                collectUseV(*ip, &scratch);
                for (int32_t s : scratch) {
                    if (s < 0) continue;
                    auto it = mark.find(s);
                    if (it == mark.end() || it->second != ver) u.push_back(s);
                }
            } else {
                int32_t df = 0;
                collectUseF(*ip, &scratch);
                for (int32_t s : scratch) {
                    if (s < 0) continue;
                    auto it = mark.find(s);
                    if (it == mark.end() || it->second != ver) u.push_back(s);
                }
                if (defFOf(*ip, &df) && df >= 0) {
                    d.push_back(df);
                    mark[df] = ver;
                }
            }
        }
        std::sort(u.begin(), u.end());
        u.erase(std::unique(u.begin(), u.end()), u.end());
        std::sort(d.begin(), d.end());
        d.erase(std::unique(d.begin(), d.end()), d.end());
        useSets[(size_t)b.id] = std::move(u);
        defSets[(size_t)b.id] = std::move(d);
    }
    const std::vector<int> order = f2_->rpo();
    std::vector<int32_t> lo, li;
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto rit = order.rbegin(); rit != order.rend(); ++rit) {
            const int bid = *rit;
            lo.clear();
            for (int s : f2_->blocks[(size_t)bid].succs) {
                lo.insert(lo.end(), liveIn[(size_t)s].begin(), liveIn[(size_t)s].end());
            }
            std::sort(lo.begin(), lo.end());
            lo.erase(std::unique(lo.begin(), lo.end()), lo.end());
            li = useSets[(size_t)bid];
            for (int32_t s : lo) {
                if (!std::binary_search(defSets[(size_t)bid].begin(),
                                        defSets[(size_t)bid].end(), s)) {
                    li.push_back(s);
                }
            }
            std::sort(li.begin(), li.end());
            li.erase(std::unique(li.begin(), li.end()), li.end());
            if (li != liveIn[(size_t)bid] || lo != liveOut[(size_t)bid]) {
                liveIn[(size_t)bid] = li;
                liveOut[(size_t)bid] = lo;
                changed = true;
            }
        }
    }
    return liveIn;
}

// f 域：_match_group 命中的组头 MOV_F 标记为不可删除。
// 组只在块内直线区段上——按块坐标 (bid, k) 记（后续容器只尾部 append）。
void DomainAlloc::markGroupHeads() {
    for (const Block& b : f2_->blocks) {
        const std::vector<LirInstr>& ins = b.instrs;
        int k = 0;
        const int n = (int)ins.size();
        while (k < n) {
            GroupDesc g;
            if (!matchGroup(ins, k, &g)) {
                k++;
                continue;
            }
            for (int h : g.heads) {
                if (ins[(size_t)h].op != LIR_MOV_F) continue;
                std::vector<uint8_t>& fl = protectedFlags_[b.id];
                if ((int)fl.size() < n) fl.resize((size_t)n, 0);
                fl[(size_t)h] = 1;
            }
            k += g.len;
        }
    }
}

// 块参数与入边拷贝（临界边先拆分）。
void DomainAlloc::insertParams(const std::vector<std::vector<int32_t>>& liveIn) {
    std::map<std::pair<int, int>, SsaVal*> params;
    for (const Block& b : f2_->blocks) {
        if (!reach_.count(b.id) || b.preds.size() < 2) continue;
        const std::vector<int32_t>& lv = liveIn[(size_t)b.id];
        for (int32_t s : lv) {  // 升序 = Python sorted()
            if (isDomainSlot(s) && !carry_.count(s)) params[{b.id, s}] = nullptr;
        }
    }
    if (params.empty()) {
        params_ = std::move(params);
        return;
    }
    std::unordered_map<int, int> succCount;
    for (const Block& b : f2_->blocks) {
        for (int s : b.succs) succCount[s]++;
    }
    // 临界边拆分（pred 多后继 ∧ succ 多前驱 ∧ succ 需要参数）
    const int nOrig = (int)f2_->blocks.size();  // list(f2.blocks) 快照
    for (int bi = 0; bi < nOrig; bi++) {
        const Block& b = f2_->blocks[(size_t)bi];
        if (!reach_.count(b.id) || b.succs.size() < 2) continue;
        const std::vector<int> succs = b.succs;  // list(b.succs) 快照
        for (int s : succs) {
            if (succCount[s] < 2) continue;
            bool needs = false;
            {
                for (int32_t x : liveIn[(size_t)s]) {
                    if (isDomainSlot(x) && !carry_.count(x) && params.count({s, x})) {
                        needs = true;
                        break;
                    }
                }
            }
            if (needs) f2_->splitEdge(bi, s);
        }
    }
    f2_->rebuildCfg();
    // 拆分产生了新块：可达集必须立即重算——mid 块就是参数拷贝的落点。
    reach_ = f2_->reachable();
    paramCopy_.assign(f2_->blocks.size(), {});
    std::vector<std::pair<int, int>> keys;
    for (const auto& kv : params) keys.push_back(kv.first);
    std::vector<std::pair<int, int>> toErase;
    for (const auto& key : keys) {
        Block& blk = f2_->blocks[(size_t)key.first];
        if (blk.preds.empty()) {
            toErase.push_back(key);
            continue;
        }
        SsaVal* pv = newVal(key.second, KIND_SSA);
        params[key] = pv;
        std::vector<int> preds = blk.preds;
        std::sort(preds.begin(), preds.end());
        for (int p : preds) {
            if (!reach_.count(p)) continue;  // 不可达前驱的边运行期不可达
            Block& pb = f2_->blocks[(size_t)p];
            LirInstr cp(domain_ == 'v' ? LIR_MOV_V : LIR_MOV_F);
            cp.dst = -1;  // dst 占位：改写期填颜色
            cp.a = key.second;
            pb.instrs.push_back(cp);  // 块尾 = 进该边前最后执行
            std::vector<std::pair<SsaVal*, int32_t>>& pcv = paramCopy_[(size_t)p];
            if (pcv.size() < pb.instrs.size()) {
                pcv.resize(pb.instrs.size(), {nullptr, -1});
            }
            pcv[pb.instrs.size() - 1] = {pv, key.second};
        }
    }
    for (const auto& k : toErase) params.erase(k);
    params_ = std::move(params);
}

// 支配树重命名（显式栈 DFS，复刻递归 process 的访问序与栈弹出时机）。
void DomainAlloc::rename(const std::vector<std::pair<int, int>>& idomSeq) {
    std::map<int, std::vector<int>> children;
    for (const auto& kv : idomSeq) {
        if (kv.first != kv.second) children[kv.second].push_back(kv.first);
    }
    std::unordered_map<int32_t, std::vector<SsaVal*>> stack;  // slot -> def 栈
    std::unordered_map<int, std::vector<std::pair<int32_t, SsaVal*>>> blockParams;
    for (const auto& kv : params_) {
        blockParams[kv.first.first].push_back({kv.first.second, kv.second});
    }

    // 当前版本；无定义时的兜底（carry/global 单值或入口值）。入口值必须缓存。
    auto current = [&](int32_t s) -> SsaVal* {
        auto st = stack.find(s);
        if (st != stack.end() && !st->second.empty()) return st->second.back();
        auto fx = fixed_.find(s);
        if (fx != fixed_.end()) return fx->second;
        SsaValKind kind;
        if (!isDomainSlot(s)) {
            kind = KIND_GLOBAL;
        } else if (carry_.count(s)) {
            kind = KIND_CARRY;
        } else {
            kind = KIND_ENTRY;
        }
        SsaVal* v = newVal(s, kind);
        fixed_[s] = v;
        return v;
    };

    auto addUse = [&](SeqEntry& e, int32_t s) {
        for (const auto& pr : e.useVals) {
            if (pr.first == s) return;  // dict：重复槽只留首插入
        }
        e.useVals.push_back({s, current(s)});
    };

    struct Frame {
        int bid = 0;
        size_t childIdx = 0;
        std::vector<std::pair<int32_t, size_t>> pushed;
    };

    auto processBlock = [&](int bid, std::vector<std::pair<int32_t, size_t>>* pushed) {
        Block& blk = f2_->blocks[(size_t)bid];
        auto bpIt = blockParams.find(bid);
        if (bpIt != blockParams.end()) {
            for (const auto& sp : bpIt->second) {  // (bid,s) 升序 = Python 插入序
                stack[sp.first].push_back(sp.second);
                pushed->push_back({sp.first, stack[sp.first].size() - 1});
            }
        }
        std::vector<SeqEntry> seq;
        std::vector<int32_t> useScratch;  // 复用缓冲：rename 热路径零分配
        const int nBody = (int)blk.instrs.size();
        for (int k = 0; k <= nBody; k++) {
            LirInstr* ip = nullptr;
            if (k < nBody) {
                ip = &blk.instrs[(size_t)k];
            } else if (blk.hasTerm) {
                ip = &blk.term;
            } else {
                break;
            }
            SeqEntry e;
            e.i = ip;
            const std::vector<std::pair<SsaVal*, int32_t>>* pcv =
                ((size_t)bid < paramCopy_.size()) ? &paramCopy_[(size_t)bid] : nullptr;
            if (k < nBody && pcv != nullptr && k < (int)pcv->size() &&
                (*pcv)[(size_t)k].first != nullptr) {
                const int32_t s = (*pcv)[(size_t)k].second;
                e.useVals.push_back({s, current(s)});
                e.defVal = (*pcv)[(size_t)k].first;
                e.isParamCopy = true;
                e.paramSrc = s;
                seq.push_back(std::move(e));
                continue;
            }
            useSlotsInto(*ip, useScratch);
            for (int32_t s : useScratch) addUse(e, s);
            // _src_op 的到达值快照（v 域）：必须在 def 压栈之前记录。
            if (domain_ == 'v' && ip->srcOp) {
                srcSync_[ip] = {current(ip->srcOp->a), current(ip->srcOp->b)};
            }
            const int32_t ds = defSlot(*ip);
            if (ds >= 0) {
                if (carry_.count(ds)) {
                    // 循环携带槽不版本化（与 N-02 的契约）：所有定义共享同一值。
                    e.defVal = current(ds);
                } else {
                    SsaVal* dv = newVal(ds, KIND_SSA);
                    stack[ds].push_back(dv);
                    pushed->push_back({ds, stack[ds].size() - 1});
                    e.defVal = dv;
                }
            }
            {
                auto pfIt = protectedFlags_.find(bid);
                e.isProtected = pfIt != protectedFlags_.end() &&
                                (size_t)k < pfIt->second.size() && pfIt->second[(size_t)k] != 0;
            }
            seq.push_back(std::move(e));
        }
        blockSeq_[(size_t)bid] = std::move(seq);
        seqDone_[(size_t)bid] = 1;
        blockSeqOrder_.push_back(bid);
    };
    blockSeq_.assign(f2_->blocks.size(), {});
    seqDone_.assign(f2_->blocks.size(), 0);

    std::vector<Frame> fs;
    // Python 语义：process(bid) 先处理块体（参数/定义入栈、seq 构建），
    // 再递归 children（子块可见父块的 def 栈），最后弹栈。
    auto pushFrame = [&](int bid) {
        fs.push_back(Frame{bid, 0, {}});
        processBlock(bid, &fs.back().pushed);
    };
    pushFrame(f2_->entry);
    while (!fs.empty()) {
        const size_t top = fs.size() - 1;  // 索引访问：push 子帧会使引用失效
        auto cit = children.find(fs[top].bid);
        bool descended = false;
        if (cit != children.end()) {
            while (fs[top].childIdx < cit->second.size()) {
                const int c = cit->second[fs[top].childIdx++];
                if (reach_.count(c)) {
                    pushFrame(c);
                    descended = true;
                    break;
                }
            }
        }
        if (descended) continue;
        for (auto it = fs[top].pushed.rbegin(); it != fs[top].pushed.rend(); ++it) {
            auto st = stack.find(it->first);
            if (st != stack.end() && st->second.size() > it->second) {
                st->second.resize(it->second);
            }
        }
        fs.pop_back();
    }
    for (const Block& b : f2_->blocks) {
        if (!seqDone_[(size_t)b.id]) {
            blockSeq_[(size_t)b.id] = {};  // 不可达块：空序列；改写期单独映射原槽号
            blockSeqOrder_.push_back(b.id);
        }
    }
}

// 值级活跃性（逐点）+ 区间包络。
// 容器：live_in/live_out 用「升序去重向量」（std::set 的等价，无节点分配）；
// 逐点 live_at 不再物化——包络在反向扫描里直接聚合（min/max 与顺序无关）。
void DomainAlloc::intervals() {
    order_ = layoutOrder(*f2_);
    int p = 0;
    for (int bid : order_) {
        for (SeqEntry& e : blockSeq_[(size_t)bid]) {
            e.ppos = p++;
        }
    }
    nPoints_ = p;
    const size_t nb = f2_->blocks.size();
    std::vector<std::vector<int>> useSets(nb), defSets(nb);
    std::vector<int32_t> dvMark(vals_.size(), -1);  // 版本化成员标记（块 id 作版本）
    for (int bid : order_) {
        std::vector<int> uv, dv;
        for (const SeqEntry& e : blockSeq_[(size_t)bid]) {
            // 只收「向上暴露」的使用（同块内先定义后使用的读取不算）。
            for (const auto& pr : e.useVals) {
                if (dvMark[(size_t)pr.second->vid] != bid) uv.push_back(pr.second->vid);
            }
            if (e.defVal) {
                dvMark[(size_t)e.defVal->vid] = bid;
                dv.push_back(e.defVal->vid);
            }
        }
        std::sort(uv.begin(), uv.end());
        uv.erase(std::unique(uv.begin(), uv.end()), uv.end());
        std::sort(dv.begin(), dv.end());
        dv.erase(std::unique(dv.begin(), dv.end()), dv.end());
        useSets[(size_t)bid] = std::move(uv);
        defSets[(size_t)bid] = std::move(dv);
    }
    liveIn_.assign(nb, {});
    liveOut_.assign(nb, {});
    bool changed = true;
    std::vector<int> lo, li;
    while (changed) {
        changed = false;
        for (auto rit = order_.rbegin(); rit != order_.rend(); ++rit) {
            const int bid = *rit;
            lo.clear();
            for (int s : f2_->blocks[(size_t)bid].succs) {
                const std::vector<int>& lich = liveIn_[(size_t)s];
                lo.insert(lo.end(), lich.begin(), lich.end());
            }
            std::sort(lo.begin(), lo.end());
            lo.erase(std::unique(lo.begin(), lo.end()), lo.end());
            li = useSets[(size_t)bid];
            for (int v : lo) {
                if (!std::binary_search(defSets[(size_t)bid].begin(),
                                        defSets[(size_t)bid].end(), v)) {
                    li.push_back(v);
                }
            }
            std::sort(li.begin(), li.end());
            li.erase(std::unique(li.begin(), li.end()), li.end());
            if (li != liveIn_[(size_t)bid] || lo != liveOut_[(size_t)bid]) {
                liveIn_[(size_t)bid] = li;
                liveOut_[(size_t)bid] = lo;
                changed = true;
            }
        }
    }
    for (SsaVal& v : vals_) {
        v.start = -1;
        v.end = -1;
    }
    auto touch = [&](int vid, int ppos) {
        SsaVal* v = &vals_[(size_t)vid];
        v->start = (v->start < 0) ? ppos : std::min(v->start, ppos);
        v->end = (v->end < 0) ? ppos : std::max(v->end, ppos);
    };
    for (int bid : order_) {
        std::vector<SeqEntry>& seqB = blockSeq_[(size_t)bid];
        std::vector<int> lo = liveOut_[(size_t)bid];
        for (int k = (int)seqB.size() - 1; k >= 0; k--) {
            const SeqEntry& e = seqB[(size_t)k];
            const int ppos = e.ppos;
            for (int vid : lo) touch(vid, ppos);
            if (e.defVal) {
                touch(e.defVal->vid, ppos);
                sortedErase(lo, e.defVal->vid);
            }
            for (const auto& pr : e.useVals) sortedInsert(lo, pr.second->vid);
        }
    }
    for (SsaVal& v : vals_) {
        if (v.start < 0) v.start = 0;
        if (v.end < 0) v.end = v.start;
    }
}

// 值的本地形态类（v 域）：1='num' 0='nonnum'。
// 本地、保守、无不动点（G-11：只损失合并机会，不产生错误共享）。
std::vector<int8_t> DomainAlloc::valueForms() {
    std::vector<int8_t> forms(vals_.size(), -1);
    // def_classes: vid -> (hasNum, hasNon)
    std::unordered_map<int, std::pair<bool, bool>> defClasses;
    auto constIsNum = [&](int32_t idx) -> bool {
        if (pool_ == nullptr || idx < 0 || idx >= (int32_t)pool_->size()) return false;
        const LirConstVal& v = (*pool_)[(size_t)idx];
        return v.kind == LirConstVal::Kind::Int || v.kind == LirConstVal::Kind::Float;
    };
    for (int bid : blockSeqOrder_) {  // MOV 单层传播依赖处理序（照抄）
        for (const SeqEntry& e : blockSeq_[bid]) {
            if (!e.defVal || e.defVal->kind == KIND_GLOBAL) continue;
            const uint8_t op = e.i->op;
            bool isNum = false;
            if (op == LIR_CONST_VAL) {
                isNum = constIsNum(e.i->a);
            } else if (op == LIR_ARITH_GEN && e.i->pred >= 1 && e.i->pred <= 6) {
                isNum = true;
            } else if (op == LIR_UNARY_GEN && e.i->pred == 1) {
                isNum = true;
            } else if (op == LIR_MOV_V) {
                SsaVal* src = nullptr;
                for (const auto& pr : e.useVals) {
                    if (pr.first == e.i->a) {
                        src = pr.second;
                        break;
                    }
                }
                auto dit = src ? defClasses.find(src->vid) : defClasses.end();
                isNum = src != nullptr && dit != defClasses.end() && dit->second.first &&
                        !dit->second.second;
            }
            auto& cls = defClasses[e.defVal->vid];
            if (isNum) {
                cls.first = true;
            } else {
                cls.second = true;
            }
        }
    }
    for (const auto& kv : defClasses) {
        const bool num = kv.second.first && !kv.second.second;
        if (kv.first >= 0 && kv.first < (int)forms.size()) forms[(size_t)kv.first] = num ? 1 : 0;
    }
    for (const SsaVal& v : vals_) {
        if (v.kind == KIND_GLOBAL) continue;
        if (forms[(size_t)v.vid] < 0) forms[(size_t)v.vid] = 0;
    }
    return forms;
}

// 干涉图（0 重构：加入事件法）+ MOV 合并候选 + v 域形态边。
// 实现：原始边数组（两方向）→ 排序去重 → CSR 平铺。邻接查询二分、
// 邻接迭代升序（与 std::set 语义一致，着色的 forbidden 累积序不变）。
void DomainAlloc::buildGraph() {
    const bool dbg = envOn("QOT_DBG_SSA_TIME");
    const int dIdx = (domain_ == 'v') ? 0 : 1;
    auto tnow = [] { return std::chrono::steady_clock::now(); };
    auto tick = [&](int slot, std::chrono::steady_clock::time_point t0) {
        if (!dbg) return;
        g_ssaStats.ms[dIdx][slot] +=
            std::chrono::duration<double, std::milli>(tnow() - t0).count();
    };
    auto t0 = tnow();
    edgeKey_.clear();
    copyRaw_.clear();
    // 预容量：每程序点的 def/加边事件各贡献 |L| 条边（含两方向），按经验放大。
    edgeKey_.reserve((size_t)nPoints_ * 4 + 16);
    copyRaw_.reserve((size_t)nPoints_ / 2 + 16);
    auto addEdge = [&](int a, int b) {
        if (a == b) return;
        edgeKey_.push_back(((uint64_t)(uint32_t)a << 32) | (uint32_t)b);
        edgeKey_.push_back(((uint64_t)(uint32_t)b << 32) | (uint32_t)a);
    };
    for (auto rit = order_.rbegin(); rit != order_.rend(); ++rit) {
        const int bid = *rit;
        std::vector<SeqEntry>& seqB = blockSeq_[(size_t)bid];
        std::vector<int> L = liveOut_[(size_t)bid];  // 升序去重向量
        for (int k = (int)seqB.size() - 1; k >= 0; k--) {
            const SeqEntry& e = seqB[(size_t)k];
            if (e.defVal) {
                const int d = e.defVal->vid;
                if (e.i->op == movOp_ && !e.isProtected && e.defVal->kind != KIND_CARRY) {
                    // 循环携带槽的所有写共享同一个 SsaVal；与源值合并会让
                    // 循环内的后续写覆盖仍活跃的源（如 i=from 后 i 自增）。
                    for (const auto& pr : e.useVals) {
                        if (pr.second->kind != KIND_GLOBAL) {
                            copyRaw_.push_back(normPair(d, pr.second->vid));
                        }
                    }
                }
                if (e.i->op == LIR_MAKE_ARRAY || e.i->op == LIR_MAKE_DICT) {
                    // cgen 的容器构造先写 dst 再读 args → 强制 def–arg 边。
                    for (const auto& pr : e.useVals) {
                        if (pr.second->kind != KIND_GLOBAL) addEdge(d, pr.second->vid);
                    }
                }
                for (int other : L) addEdge(d, other);
                sortedErase(L, d);
            }
            for (const auto& pr : e.useVals) {
                const int vid = pr.second->vid;
                if (!std::binary_search(L.begin(), L.end(), vid)) {
                    for (int other : L) addEdge(vid, other);
                    sortedInsert(L, vid);
                }
            }
        }
    }
    // 形态感知（v 域）：不同「本地形态类」的值不得共享颜色。
    if (domain_ == 'v') {
        const std::vector<int8_t> forms = valueForms();
        std::vector<int> nums, nonnums;  // form_keys sorted → ['nonnum', 'num']
        for (const SsaVal& v : vals_) {
            if (v.kind == KIND_GLOBAL) continue;
            if (forms[(size_t)v.vid] == 1) {
                nums.push_back(v.vid);
            } else {
                nonnums.push_back(v.vid);
            }
        }
        for (int a : nonnums) {
            for (int b : nums) addEdge(a, b);
        }
    }
    tick(PH_BG_WALK, t0);
    t0 = tnow();
    // CSR 化：计数分桶 → 段内排序（免全局排序；邻接成员判定是二分，
    // 重复边无害，省去全局去重）。
    const size_t n = vals_.size();
    adjStart_.assign(n + 1, 0);
    for (uint64_t k : edgeKey_) adjStart_[(size_t)(k >> 32) + 1]++;
    for (size_t k = 1; k <= n; k++) adjStart_[k] += adjStart_[k - 1];
    adjFlat_.resize(edgeKey_.size());
    {
        std::vector<int32_t> cursor(adjStart_.begin(), adjStart_.end() - 1);
        for (uint64_t k : edgeKey_) {
            adjFlat_[(size_t)cursor[(size_t)(k >> 32)]++] = (int32_t)(uint32_t)(k & 0xFFFFFFFFu);
        }
    }
    for (size_t v = 0; v < n; v++) {
        if (adjStart_[v + 1] - adjStart_[v] > 1) {
            std::sort(adjFlat_.begin() + adjStart_[v], adjFlat_.begin() + adjStart_[v + 1]);
        }
    }
    tick(PH_BG_SORT, t0);
    t0 = tnow();
    std::sort(copyRaw_.begin(), copyRaw_.end());
    copyRaw_.erase(std::unique(copyRaw_.begin(), copyRaw_.end()), copyRaw_.end());
    adjCopyStart_.assign(n + 1, 0);
    for (const auto& e : copyRaw_) adjCopyStart_[(size_t)e.first + 1]++;
    for (size_t k = 1; k <= n; k++) adjCopyStart_[k] += adjCopyStart_[k - 1];
    adjCopyFlat_.resize(copyRaw_.size());
    {
        std::vector<int32_t> cursor(adjCopyStart_.begin(), adjCopyStart_.end() - 1);
        for (const auto& e : copyRaw_) {
            adjCopyFlat_[(size_t)cursor[(size_t)e.first]++] = e.second;
        }
    }
    tick(PH_BG_CSR, t0);
    if (envOn("QOT_DBG_SSA")) {
        std::fprintf(stderr, "[ssa-graph:%c] pts=%d edges=%zu copies=%zu vals=%zu\n", domain_,
                     (int)nPoints_, edgeKey_.size(), copyRaw_.size(), vals_.size());
    }
}

bool DomainAlloc::adjacent(int a, int b) const {
    return std::binary_search(adjFlat_.begin() + adjStart_[(size_t)a],
                              adjFlat_.begin() + adjStart_[(size_t)a + 1], b);
}

// 合并 + 着色（SSA 弦图贪心）。
int DomainAlloc::allocate() {
    const bool dbgTime = envOn("QOT_DBG_SSA_TIME");
    const int dIdx = (domain_ == 'v') ? 0 : 1;
    const auto clockNow = [] {
        return std::chrono::steady_clock::now();
    };
    const auto dbgTick = [&](const char* phase, std::chrono::steady_clock::time_point t0) {
        if (!dbgTime) return;
        const double ms = std::chrono::duration<double, std::milli>(clockNow() - t0).count();
        const int k = (std::strcmp(phase, "bldGraph") == 0)   ? PH_BLD
                      : (std::strcmp(phase, "coalesce") == 0) ? PH_COALESCE
                                                              : PH_COLOR;
        g_ssaStats.ms[dIdx][k] += ms;
    };
    std::chrono::steady_clock::time_point tp = clockNow();
    const int nb = (domain_ == 'v') ? f_->n_bind_slots : 0;
    const int base = nb;
    buildGraph();
    dbgTick("bldGraph", tp);
    tp = clockNow();

    // 并查集（非 global 值；稠密数组版，路径压缩）
    const size_t nv = vals_.size();
    std::vector<int32_t> parent(nv, -1);
    auto find = [&](int v) -> int {
        int r = v;
        while (parent[(size_t)r] >= 0 && parent[(size_t)r] != r) r = parent[(size_t)r];
        while (parent[(size_t)v] >= 0 && parent[(size_t)v] != r) {
            const int nxt = parent[(size_t)v];
            parent[(size_t)v] = r;
            v = nxt;
        }
        return r;
    };
    std::vector<SsaVal*> valsNg;
    for (SsaVal& v : vals_) {
        if (v.kind != KIND_GLOBAL) valsNg.push_back(&v);
    }
    for (SsaVal* v : valsNg) parent[(size_t)v->vid] = v->vid;
    std::vector<std::vector<int>> members(nv);
    for (SsaVal* v : valsNg) members[(size_t)v->vid].push_back(v->vid);

    auto classesMergeable = [&](const std::vector<int>& ra, const std::vector<int>& rb) {
        for (int x : ra) {
            for (int y : rb) {
                if (adjacent(x, y) && !isCopyEdge(x, y)) {
                    return false;
                }
            }
        }
        return true;
    };
    auto listOf = [&](int r) -> const std::vector<int>& {
        return members[(size_t)r];  // 不变量：root 的成员表恒非空
    };
    auto unionVals = [&](SsaVal* a, SsaVal* b) {
        int ra = find(a->vid), rb = find(b->vid);
        if (ra == rb) return;
        std::vector<int> ma = std::move(members[(size_t)ra]);  // 移动语义
        std::vector<int> mb = std::move(members[(size_t)rb]);
        if (ma.size() < mb.size()) {
            std::swap(ra, rb);
            std::swap(ma, mb);
        }
        parent[(size_t)rb] = ra;
        ma.insert(ma.end(), mb.begin(), mb.end());
        members[(size_t)ra] = std::move(ma);
        members[(size_t)rb].clear();
    };

    // 合并：按扫描序处理拷贝对（保守贪心，精确跨类检查）。
    size_t nCand = 0, nCheck = 0;
    for (int bid : order_) {
        for (SeqEntry& e : blockSeq_[(size_t)bid]) {
            if (e.i->op != movOp_ || !e.defVal || e.useVals.size() != 1) continue;
            if (e.isProtected && !e.isParamCopy) continue;
            SsaVal* src = e.useVals[0].second;
            if (src->kind == KIND_GLOBAL || src == e.defVal) continue;
            nCand++;
            const int ra = find(e.defVal->vid), rb = find(src->vid);
            if (ra == rb) continue;
            const std::vector<int>& la = listOf(ra);
            const std::vector<int>& lb = listOf(rb);
            nCheck += la.size() * lb.size();
            if (classesMergeable(la, lb)) unionVals(e.defVal, src);
        }
    }
    if (envOn("QOT_DBG_SSA")) {
        std::fprintf(stderr, "[ssa-cand:%c] cand=%zu checks=%zu vals=%zu\n", domain_, nCand,
                     nCheck, vals_.size());
    }
    // 钉形参（v 域）：entry/carry 形参槽 → 颜色 = 槽号。
    if (domain_ == 'v') {
        for (SsaVal* v : valsNg) {
            if ((v->kind == KIND_ENTRY || v->kind == KIND_CARRY) && v->slot >= 0 &&
                v->slot < nb) {
                v->color = v->slot;
            }
        }
    }
    dbgTick("coalesce", tp);
    tp = clockNow();
    // 着色：按类起点排序的贪心（稳定排序复刻 Python sorted 平局序）。
    std::vector<std::vector<SsaVal*>> classList;  // 根首现序 = vals(vid) 序
    std::vector<int32_t> rootIdx(nv, -1);
    for (SsaVal* v : valsNg) {
        const int r = find(v->vid);
        if (rootIdx[(size_t)r] < 0) {
            rootIdx[(size_t)r] = (int32_t)classList.size();
            classList.push_back({v});
        } else {
            classList[(size_t)rootIdx[(size_t)r]].push_back(v);
        }
    }
    // 排序键预计算（比较器里逐次求 min/max 是 O(|class|) × O(k log k) 的隐藏平方）。
    std::vector<size_t> idxs(classList.size());
    for (size_t k = 0; k < idxs.size(); k++) idxs[k] = k;
    const int32_t kInf = std::numeric_limits<int32_t>::max();
    std::vector<std::pair<int32_t, int32_t>> classKey(classList.size(), {kInf, -kInf});
    for (size_t k = 0; k < classList.size(); k++) {
        int32_t mn = kInf, mx = -kInf;
        for (SsaVal* m : classList[k]) {
            mn = std::min(mn, m->start);
            mx = std::max(mx, m->end);
        }
        classKey[k] = {mn, mx};
    }
    std::stable_sort(idxs.begin(), idxs.end(), [&](size_t a, size_t b) {
        if (classKey[a].first != classKey[b].first) return classKey[a].first < classKey[b].first;
        return classKey[a].second < classKey[b].second;
    });
    for (size_t ci : idxs) {
        std::vector<SsaVal*>& ms = classList[ci];
        SsaVal* pinned = nullptr;
        for (SsaVal* m : ms) {
            if (m->color >= 0) {
                pinned = m;
                break;
            }
        }
        if (pinned) {
            for (SsaVal* m : ms) m->color = pinned->color;
            continue;
        }
        std::vector<int> forbidden;  // 颜色数 ≤ 度数+1，线性查找比 set 节点分配快
        forbidden.reserve(16);
        for (SsaVal* m : ms) {
            const size_t vid = (size_t)m->vid;
            for (int32_t k = adjStart_[vid]; k < adjStart_[vid + 1]; k++) {
                const int nbVid = adjFlat_[(size_t)k];
                if (nbVid < 0 || nbVid >= (int)vals_.size()) continue;
                SsaVal* other = &vals_[(size_t)nbVid];
                if (other->color >= 0 && !isCopyEdge(m->vid, nbVid)) {
                    if (std::find(forbidden.begin(), forbidden.end(), other->color) ==
                        forbidden.end()) {
                        forbidden.push_back(other->color);
                    }
                }
            }
        }
        int c = base;
        while (std::find(forbidden.begin(), forbidden.end(), c) != forbidden.end()) c++;
        for (SsaVal* m : ms) m->color = c;
    }
    int mx = (base > 0) ? base - 1 : 0;
    for (const SsaVal& v : vals_) {
        if (v.color >= 0) mx = std::max(mx, v.color);
    }
    const int ncolors = mx + 1;
    dbgTick("color", tp);
    if (envOn("QOT_DBG_SSA")) {
        std::fprintf(stderr, "[ssa:%c] ncolors=%d vals=%d\n", domain_, ncolors,
                     (int)vals_.size());
    }
    return std::max(ncolors, nb);
}

// 传递死定义：纯指令且其定义值全函数无使用 → 可删。
std::vector<uint8_t> DomainAlloc::findDeadDefs() {
    const size_t nv = vals_.size();
    std::vector<int32_t> uses(nv, 0);
    for (int bid : blockSeqOrder_) {
        for (const SeqEntry& e : blockSeq_[bid]) {
            for (const auto& pr : e.useVals) uses[(size_t)pr.second->vid]++;
        }
    }
    auto isPure = [&](uint8_t op) {
        if (domain_ == 'v') {
            return op == LIR_CONST_VAL || op == LIR_MOV_V || op == LIR_ARITH_GEN ||
                   op == LIR_UNARY_GEN;
        }
        // CONST_F64/STORE_F64/LOAD_F64/CMP_F 是 F64 组成员，绝不可删。
        return op == LIR_CONST_F64 || op == LIR_MOV_F ||
               (op >= LIR_ADD_F && op <= LIR_POW_F) || op == LIR_NEG_F;
    };
    std::vector<uint8_t> dead(nv, 0);
    bool changed = true;
    while (changed) {
        changed = false;
        for (int bid : blockSeqOrder_) {
            for (const SeqEntry& e : blockSeq_[bid]) {
                if (!e.defVal || dead[(size_t)e.defVal->vid]) continue;
                if (!isPure(e.i->op)) continue;
                if (uses[(size_t)e.defVal->vid] != 0) continue;
                dead[(size_t)e.defVal->vid] = 1;
                for (const auto& pr : e.useVals) {
                    int32_t& u = uses[(size_t)pr.second->vid];
                    if (u > 0) {
                        u -= 1;
                        changed = true;
                    }
                }
            }
        }
    }
    return dead;
}

void DomainAlloc::rewriteDef(LirInstr* i, int color) {
    if (domain_ == 'f') {
        i->dst = color;
        return;
    }
    int32_t s = 0;
    if (defVOf(*i, &s) && s >= 0 && !((uint32_t)s & LIR_GLOBAL_BIT)) i->dst = color;
}

// 改写可达块的操作数为颜色；同色 MOV/参数拷贝删除。
int DomainAlloc::rewrite(int ncolors, int base) {
    (void)ncolors;
    int removed = 0;
    const std::vector<uint8_t> dead = findDeadDefs();
    for (Block& b : f2_->blocks) {
        if (!reach_.count(b.id)) {
            // 不可达块：没有 block_seq 记录，直接遍历（含终结器）。
            // 操作数映射到「颜色基数 + 原槽号」的私有空间。
            auto rwUnreach = [&](LirInstr* ip, int k) {
                const std::vector<std::pair<SsaVal*, int32_t>>* pcv =
                    ((size_t)b.id < paramCopy_.size()) ? &paramCopy_[(size_t)b.id] : nullptr;
                if (k >= 0 && pcv != nullptr && k < (int)pcv->size() &&
                    (*pcv)[(size_t)k].first != nullptr) {
                    const int32_t s = (*pcv)[(size_t)k].second;
                    ip->dst = base + s;
                    ip->a = base + s;
                    return;
                }
                std::vector<std::pair<int32_t, int32_t>> mapping;
                std::vector<int32_t> uScratch;
                useSlotsInto(*ip, uScratch);
                for (int32_t s : uScratch) {
                    if (isDomainSlot(s)) mapping.push_back({s, base + s});
                }
                applyUseFieldsFlat(*ip, collectUseFields(*ip, domain_), mapping);
                const int32_t ds = defSlot(*ip);
                if (ds >= 0) rewriteDef(ip, base + ds);
            };
            for (int k = 0; k < (int)b.instrs.size(); k++) rwUnreach(&b.instrs[(size_t)k], k);
            if (b.hasTerm) rwUnreach(&b.term, -1);
            continue;
        }
        std::vector<SeqEntry>& seq = blockSeq_[b.id];
        const int nBody = (int)b.instrs.size();
        std::vector<LirInstr*> newInstrs;
        std::set<const LirInstr*> syncedDst;             // id(_src_op)：dst 已同步
        std::unordered_map<const LirInstr*, int32_t> srcOrigDst;  // 原始 dst（首见捕获）
        for (int k = 0; k < (int)seq.size(); k++) {
            SeqEntry& e = seq[(size_t)k];
            LirInstr* ip = e.i;
            const bool inBody = k < nBody;
            if (e.defVal && dead[(size_t)e.defVal->vid]) {
                removed++;
                continue;  // 传递死定义：整条删除
            }
            if (e.isParamCopy) {
                SsaVal* pv = e.defVal;
                SsaVal* src = nullptr;
                for (const auto& pr : e.useVals) {
                    if (pr.first == e.paramSrc) {
                        src = pr.second;
                        break;
                    }
                }
                if (src != nullptr && src->color == pv->color) {
                    removed++;
                    continue;  // 参数拷贝同色：删除
                }
                ip->dst = pv->color;
                if (src != nullptr) ip->a = src->color;
                if (inBody) newInstrs.push_back(ip);
                continue;
            }
            if (ip->op == movOp_ && e.defVal != nullptr && e.useVals.size() == 1 &&
                !e.isProtected) {
                SsaVal* src = e.useVals[0].second;
                if (src != nullptr && src->kind != KIND_GLOBAL &&
                    src->color == e.defVal->color) {
                    removed++;
                    continue;  // 同色 MOV：删除
                }
            }
            const int32_t dsOrig = defSlot(*ip);  // 原始槽号（改写前捕获）
            if (e.defVal != nullptr && e.defVal->color >= 0) rewriteDef(ip, e.defVal->color);
            std::vector<std::pair<int32_t, int32_t>> mapping;
            mapping.reserve(e.useVals.size());
            for (const auto& pr : e.useVals) {
                if (pr.second->color >= 0) mapping.push_back({pr.first, pr.second->color});
            }
            applyUseFieldsFlat(*ip, collectUseFields(*ip, domain_), mapping);
            if (domain_ == 'v') {
                // _src_op 同步：cgen 兜底路径按其 a/b/dst 取槽——组身指令已被
                // 本 pass 重命名，不同步 = 兜底读旧槽号（读别人的颜色）。
                auto syIt = srcSync_.find(ip);
                if (syIt != srcSync_.end() && ip->srcOp) {
                    LirInstr* sop = ip->srcOp.get();
                    SsaVal* va = syIt->second.first;
                    SsaVal* vb = syIt->second.second;
                    if (!srcOrigDst.count(sop)) srcOrigDst[sop] = sop->dst;
                    if (e.defVal != nullptr && e.defVal->color >= 0) {
                        sop->dst = e.defVal->color;  // 就地写回共享对象
                        syncedDst.insert(sop);
                    }
                    if (va != nullptr && va->color >= 0) sop->a = va->color;
                    if (vb != nullptr && vb->color >= 0) sop->b = vb->color;
                }
                // NEG 组的形态缺陷补偿：infer 的 NEG 展开只把 _src_op 挂在
                // NEG_F 上，组的 v 定义在随后的 STORE_F64 上——dst 无人同步。
                // STORE 处回看近邻未同步的 _src_op，原始 dst 一致者补同步。
                if (ip->op == LIR_STORE_F64 && e.defVal != nullptr && e.defVal->color >= 0) {
                    const int lo = std::max(-1, (int)newInstrs.size() - 4);
                    for (int j = (int)newInstrs.size() - 1; j > lo; j--) {
                        LirInstr* cand = newInstrs[(size_t)j]->srcOp.get();
                        if (cand == nullptr || syncedDst.count(cand)) continue;
                        auto so = srcOrigDst.find(cand);
                        if (so != srcOrigDst.end() && so->second == dsOrig) {
                            cand->dst = e.defVal->color;
                            syncedDst.insert(cand);
                            break;
                        }
                    }
                }
            }
            if (inBody) newInstrs.push_back(ip);
        }
        std::vector<LirInstr> fin;
        fin.reserve(newInstrs.size());
        for (LirInstr* ip : newInstrs) fin.push_back(*ip);
        b.instrs = std::move(fin);
    }
    return removed;
}

void DomainAlloc::run() {
    const bool dbgTime = envOn("QOT_DBG_SSA_TIME");
    g_ssaStats.on = g_ssaStats.on || dbgTime;
    const int dIdx = (domain_ == 'v') ? 0 : 1;
    g_ssaStats.nfn[dIdx]++;
    const auto clockNow = [] {
        return std::chrono::steady_clock::now();
    };
    const auto tFn = clockNow();
    std::chrono::steady_clock::time_point tPrev = tFn;
    const auto dbgTick = [&](const char* phase, std::chrono::steady_clock::time_point t0) {
        if (!dbgTime) return;
        const double ms = std::chrono::duration<double, std::milli>(clockNow() - t0).count();
        static const std::map<std::string, int> kIdx = {
            {"from_v1", PH_FROM},       {"liveness", PH_LIVE}, {"params", PH_PARAMS},
            {"rename", PH_RENAME},      {"intervals", PH_INTERVALS}, {"bldGraph", PH_BLD},
            {"coalesce", PH_COALESCE},  {"coloring", PH_COLOR}, {"rewrite", PH_REWRITE},
            {"to_v1", PH_TOV1}};
        auto it = kIdx.find(phase);
        if (it != kIdx.end()) g_ssaStats.ms[dIdx][it->second] += ms;
        tPrev = clockNow();
    };
    (void)tPrev;
    std::chrono::steady_clock::time_point tp = clockNow();
    const int slotsBefore = (domain_ == 'v') ? f_->n_slots_v : f_->n_slots_f;
    f2mem_ = fromV1(*f_);
    reach_ = f2_->reachable();
    if (protectedGroups_) markGroupHeads();
    dbgTick("from_v1", tp);
    tp = clockNow();
    const std::map<int, int> idom0 = f2_->computeIdom();
    const std::vector<Loop> loops = f2_->naturalLoops(idom0);
    const std::vector<std::vector<int32_t>> liveIn = blockLiveness();
    dbgTick("liveness", tp);
    for (const Loop& lp : loops) {
        if (lp.header < 0 || lp.header >= (int)liveIn.size()) continue;
        for (int32_t s : liveIn[(size_t)lp.header]) {
            if (isDomainSlot(s)) carry_.insert(s);
        }
    }
    insertParams(liveIn);
    dbgTick("params", tp);
    tp = clockNow();
    // 拆分/插拷贝改了 CFG：支配树必须重算。
    const std::vector<std::pair<int, int>> idomSeq = computeIdomOrdered(*f2_);
    rename(idomSeq);
    dbgTick("rename", tp);
    tp = clockNow();
    intervals();
    dbgTick("intervals", tp);
    tp = clockNow();
    const int ncolors = allocate();
    dbgTick("allocate", tp);
    bool hasUnreach = false;
    for (const Block& b : f2_->blocks) {
        if (!reach_.count(b.id)) {
            hasUnreach = true;
            break;
        }
    }
    tp = clockNow();
    const int base = ncolors;
    const int removed = rewrite(ncolors, base);
    (void)removed;
    dbgTick("rewrite", tp);
    // 不可达块占用了 [base, base+原槽数) 的私有颜色空间。
    const int finalSlots = ncolors + (hasUnreach ? slotsBefore : 0);
    if (domain_ == 'v') {
        f2_->nSlotsV = finalSlots;
    } else {
        f2_->nSlotsF = finalSlots;
    }
    tp = clockNow();
    toV1(*f2_, f_);
    dbgTick("to_v1", tp);
    if (dbgTime) {
        g_ssaStats.ms[dIdx][PH_TOTAL] +=
            std::chrono::duration<double, std::milli>(clockNow() - tFn).count();
    }
}

// v 域前置条件：只要非空、且不含 F1/F2 特征指令即可。
bool vApplicable(const LirFunction& f) {
    if (f.instrs.empty()) return false;
    for (const LirInstr& i : f.instrs) {
        if (i.op == LIR_THROW || i.op == LIR_TRY_PUSH || i.op == LIR_TRY_POP ||
            i.op == LIR_ENV_NEW || i.op == LIR_MAKE_CLOSURE || i.op == LIR_THROWVAL) {
            return false;
        }
        const SlotOps so = slotOps(i);
        for (int32_t s : so.defV) {
            if (s >= 0 && ((uint32_t)s & LIR_UPVAL_BIT)) return false;
        }
        for (int32_t s : so.useV) {
            if (s >= 0 && ((uint32_t)s & LIR_UPVAL_BIT)) return false;
        }
    }
    return true;
}

}  // namespace

int ssaRegalloc(LirProgram* prog) {
    if (envOn("QOT_NO_SSA")) return 0;
    int funcs = 0;
    for (LirFunction* f : prog->allFuncsMut()) {
        if (!vApplicable(*f)) continue;
        DomainAlloc alloc(f, 'v', &prog->const_pool, /*protectedGroups=*/false);
        alloc.run();
        funcs++;
    }
    const std::vector<std::string> errs = prog->verify();
    if (!errs.empty()) {
        cfgFail("N-03 SSA 改写后 LIR 自检失败: " + joinFirst5(errs));
    }
    return funcs;
}

int coalesceF(LirProgram* prog) {
    if (envOn("QOT_NO_FCOAL")) return 0;
    int funcs = 0;
    int inert = 0;
    std::vector<int32_t> ufScratch;
    for (LirFunction* f : prog->allFuncsMut()) {
        // 惰性快速路径：全函数没有任何 f 域操作数 ⇒ 每个 seq 条目都无 def/use、
        // 活性/参数/值集全空 ⇒ 指令流逐位不变，唯一可观测结果 = n_slots_f。
        // 该推导与 _DomainAlloc 的空域行为严格对齐（ncolors=1；不可达块另加）。
        bool fInert = true;
        for (const LirInstr& i : f->instrs) {
            int32_t df = 0;
            if (defFOf(i, &df)) {
                fInert = false;
                break;
            }
            collectUseF(i, &ufScratch);
            if (!ufScratch.empty()) {
                fInert = false;
                break;
            }
        }
        if (fInert) {
            // 惰性域的完整行为 = v1→v2→v1 往返（会把块边界显式化：非终结块的
            // 落下边补合成 JMP）＋ n_slots_f = ncolors(1) + [有不可达块 ? 原槽数 : 0]。
            const int32_t oldSlots = f->n_slots_f;
            Func2 f2 = fromV1(*f);
            bool unreach = false;
            {
                const std::set<int> reach = f2.reachable();
                for (const Block& b : f2.blocks) {
                    if (!reach.count(b.id)) {
                        unreach = true;
                        break;
                    }
                }
            }
            toV1(f2, f);
            f->n_slots_f = 1 + (unreach ? oldSlots : 0);
            funcs++;
            inert++;
            continue;
        }
        DomainAlloc alloc(f, 'f', nullptr, /*protectedGroups=*/true);
        alloc.run();
        funcs++;
    }
    if (envOn("QOT_DBG_SSA")) {
        std::fprintf(stderr, "[ssa-fcoal] funcs=%d inert=%d\n", funcs, inert);
    }
    const std::vector<std::string> errs = prog->verify();
    if (!errs.empty()) {
        cfgFail("N-03 f 域合并后 LIR 自检失败: " + joinFirst5(errs));
    }
    return funcs;
}

}  // namespace qotc
