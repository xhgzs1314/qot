// QOT C 后端分析层（lir_cgen 的 _FuncFlow / 槽角色 / 到达定义 / 追加资格 /
// 比较融合判定 / 常量键折叠 的逐条复刻）。
#include <algorithm>
#include <cstdlib>

#include "qotc/cgen.h"

namespace qotc {

namespace {

// 有序唯一向量并集（IN/OUT 数据流的 union）。
std::vector<int32_t> mergeSorted(const std::vector<int32_t>& a,
                                 const std::vector<int32_t>& b) {
    std::vector<int32_t> out;
    out.reserve(a.size() + b.size());
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        if (j >= b.size()) {
            out.push_back(a[i++]);
        } else if (i >= a.size()) {
            out.push_back(b[j++]);
        } else if (a[i] < b[j]) {
            out.push_back(a[i++]);
        } else if (a[i] > b[j]) {
            out.push_back(b[j++]);
        } else {
            out.push_back(a[i]);
            i++;
            j++;
        }
    }
    return out;
}

bool contains(const std::vector<int32_t>& v, int32_t x) {
    return std::find(v.begin(), v.end(), x) != v.end();
}

void pushUnique(std::vector<int32_t>* v, int32_t x) {
    if (!contains(*v, x)) v->push_back(x);
}

// Python set 的 SAFE_BUILTINS（「上帝法则」安全内置白名单）。
bool isSafeBuiltin(const std::string& nm) {
    return nm == "output" || nm == "glen" || nm == "strings" || nm == "numbers" ||
           nm == "type" || nm == "gtypes" || nm == "__is_number" ||
           nm == "__iter_len" || nm == "dict_get";
}

}  // namespace

// ---------------------------------------------------------------- 槽角色

void Cgen::slotRoles(const LirInstr& i, const std::vector<std::string>& nt,
                     InstrRoles* out) const {
    out->defs.clear();
    out->reads.clear();
    out->escapes.clear();
    switch (i.op) {
        case LIR_CONST_VAL:
        case LIR_STORE_F64:
        case LIR_CMP_F:
            out->defs.push_back(i.dst);
            return;
        case LIR_LOAD_F64:
            out->reads.push_back(i.a);
            return;
        case LIR_MOV_V:
            if (i.dst == i.a) {
                out->reads.push_back(i.a);
                return;
            }
            out->defs.push_back(i.dst);
            out->escapes.push_back(i.a);
            return;
        case LIR_ARITH_GEN:
            out->defs.push_back(i.dst);
            out->reads.push_back(i.a);
            out->reads.push_back(i.b);
            return;
        case LIR_UNARY_GEN:
            out->defs.push_back(i.dst);
            out->reads.push_back(i.a);
            return;
        case LIR_BR_IF_NOT:
        case LIR_BR_IF:
            out->reads.push_back(i.a);
            return;
        case LIR_RET_V:
            out->escapes.push_back(i.a);
            return;
        case LIR_INDEX_GET:
            out->defs.push_back(i.dst);
            out->reads.push_back(i.a);
            out->reads.push_back(i.b);
            return;
        case LIR_INDEX_SET:
            out->reads.push_back(i.a);
            out->reads.push_back(i.b);
            out->escapes.push_back(i.c);
            return;
        case LIR_MAKE_ARRAY:
        case LIR_MAKE_DICT:
            out->defs.push_back(i.dst);
            out->escapes.insert(out->escapes.end(), i.args.begin(), i.args.end());
            return;
        case LIR_CALL_USER:
        case LIR_CALL_MODULE:
        case LIR_CALL_DYNAMIC:
            out->defs.push_back(i.dst);
            out->escapes.insert(out->escapes.end(), i.args.begin(), i.args.end());
            return;
        case LIR_CALL_BUILTIN: {
            const std::string nm = (0 <= i.name_idx && i.name_idx < (int)nt.size())
                                       ? nt[(size_t)i.name_idx]
                                       : std::string();
            out->defs.push_back(i.dst);
            if (isSafeBuiltin(nm)) {
                out->reads.insert(out->reads.end(), i.args.begin(), i.args.end());
            } else {
                out->escapes.insert(out->escapes.end(), i.args.begin(), i.args.end());
            }
            return;
        }
        case LIR_GUARD_NUM:
            out->reads.insert(out->reads.end(), i.args.begin(), i.args.end());
            return;
        default:
            return;
    }
}

const InstrRoles& Cgen::rolesOf(const LirFunction& f, int pc) {
    auto it = roleCache.find(&f);
    if (it == roleCache.end() || it->second.size() != f.instrs.size()) {
        std::vector<InstrRoles> v(f.instrs.size());
        for (size_t k = 0; k < f.instrs.size(); k++) {
            slotRoles(f.instrs[k], f.name_table, &v[k]);
        }
        it = roleCache.insert_or_assign(&f, std::move(v)).first;
    }
    return it->second[(size_t)pc];
}

// ---------------------------------------------------------------- 块划分

void Cgen::cfgBlocks(const LirFunction& f, std::vector<std::pair<int, int>>* blocks,
                     std::vector<int32_t>* bidOf,
                     std::vector<std::vector<int32_t>>* succs) const {
    // 块 = 线性指令区间；leader = 0 / 跳转 target / 跳转后继 / 末尾。
    const int n = (int)f.instrs.size();
    std::set<int> leaders;
    leaders.insert(0);
    leaders.insert(n);
    succs->assign((size_t)n, std::vector<int32_t>());
    for (int p = 0; p < n; p++) {
        const LirInstr& i = f.instrs[(size_t)p];
        std::vector<int32_t>& sc = (*succs)[(size_t)p];
        if (i.op == LIR_JMP) {
            sc.push_back(i.target);
        } else if (i.op == LIR_BR_IF_NOT || i.op == LIR_BR_IF || i.op == LIR_BR_F ||
                   i.op == LIR_GUARD_NUM) {
            sc.push_back(p + 1);
            sc.push_back(i.target);
        } else if (i.op == LIR_RET_V || i.op == LIR_RET_F || i.op == LIR_STOP ||
                   i.op == LIR_THROW) {
            // 无后继
        } else {
            sc.push_back(p + 1);
        }
        for (int32_t t : sc) {
            if (t >= 0 && t <= n) leaders.insert((int)t);
        }
    }
    blocks->clear();
    bidOf->assign((size_t)n, 0);
    std::vector<int> starts(leaders.begin(), leaders.end());
    for (int bi = 0; bi + 1 < (int)starts.size(); bi++) {
        const int st = starts[(size_t)bi];
        const int en = starts[(size_t)bi + 1];
        blocks->push_back(std::make_pair(st, en));
        for (int p = st; p < en; p++) (*bidOf)[(size_t)p] = bi;
    }
}

// ---------------------------------------------------------------- 跳转目标集

bool Cgen::isJumpTarget(const LirFunction& f, int pc) {
    // O(1) 集合查（原逐 pc 线性扫全函数 → 发射期 O(n²)/函数）。
    // 发射期内函数不可变 → 缓存安全。
    auto it = jumpTargetCache.find(&f);
    if (it == jumpTargetCache.end()) {
        std::set<int> s;
        const int n = (int)f.instrs.size();
        for (const LirInstr& i : f.instrs) {
            if (i.op == LIR_JMP || i.op == LIR_BR_IF_NOT || i.op == LIR_BR_IF ||
                i.op == LIR_BR_F || i.op == LIR_GUARD_NUM || i.op == LIR_GUARD_TYPE ||
                i.op == LIR_TRY_PUSH) {
                if (i.target >= 0 && i.target < n) s.insert(i.target);
            }
        }
        it = jumpTargetCache.insert_or_assign(&f, std::move(s)).first;
    }
    return it->second.count(pc) != 0;
}

// ---------------------------------------------------------------- 流分析

FuncFlow::FuncFlow(Cgen* cg, const LirFunction* f) : cg_(cg), f_(f) {
    ins_ = &f->instrs;
    n_ = (int)f->instrs.size();
    std::vector<std::vector<int32_t>> succs;
    cg->cfgBlocks(*f, &blocks_, &bidOf_, &succs);
    const int nb = (int)blocks_.size();
    preds_.assign((size_t)nb, std::vector<int32_t>());
    succB_.assign((size_t)nb, std::vector<int32_t>());
    for (int bi = 0; bi < nb; bi++) {
        const int p = blocks_[(size_t)bi].second - 1;
        for (int32_t t : succs[(size_t)p]) {
            if (t >= 0 && t < n_) {
                const int tb = bidOf_[(size_t)t];
                pushUnique(&preds_[(size_t)tb], bi);
                pushUnique(&succB_[(size_t)bi], tb);
            }
        }
    }
    // 每指令槽角色只算一次（纯函数，缓存安全）。走 Cgen 的 per-函数缓存：
    // appendEligible/cmpFusable 已先算过时这里免一次全量重算。
    roles_.assign((size_t)n_, InstrRoles());
    for (int p = 0; p < n_; p++) roles_[(size_t)p] = cg->rolesOf(*f, p);
    // 槽 → 定义 pc 升序表（每指令至多 1 个 def 槽，构造成本 O(n)）。
    for (int p = 0; p < n_; p++) {
        for (int32_t s : roles_[(size_t)p].defs) dmap_[s].push_back(p);
    }
}

const std::pair<std::vector<std::vector<int32_t>>, std::vector<std::vector<int32_t>>>&
FuncFlow::slotFlow(int32_t x) const {
    auto it = inout_.find(x);
    if (it != inout_.end()) return it->second;
    static const std::vector<int32_t> kEmpty;
    const std::vector<int32_t>& dl =
        (dmap_.count(x) != 0) ? dmap_.find(x)->second : kEmpty;
    const int nb = (int)blocks_.size();
    std::vector<std::vector<int32_t>> gen((size_t)nb);
    std::vector<std::vector<int32_t>> IN((size_t)nb);
    std::vector<std::vector<int32_t>> OUT((size_t)nb);
    std::vector<char> has((size_t)nb, 0);
    std::vector<char> inwork((size_t)nb, 0);
    std::vector<int> work;
    // dl 升序：同块后写的覆盖先写的 → 自然落成「块内最后一个定义」；
    // 工作表从含 def 的块起种（⊥ 上单调，其余块 IN 恒空无需迭代）。
    for (int32_t p : dl) {
        const int bi = bidOf_[(size_t)p];
        gen[(size_t)bi].assign(1, p);
        has[(size_t)bi] = 1;
        if (!inwork[(size_t)bi]) {
            inwork[(size_t)bi] = 1;
            work.push_back(bi);
        }
    }
    while (!work.empty()) {
        const int bi = work.back();
        work.pop_back();
        inwork[(size_t)bi] = 0;
        std::vector<int32_t> ni;
        for (int q : preds_[(size_t)bi]) {
            ni = mergeSorted(ni, OUT[(size_t)q]);
        }
        IN[(size_t)bi] = ni;
        const std::vector<int32_t>& no = has[(size_t)bi] ? gen[(size_t)bi] : ni;
        if (OUT[(size_t)bi] != no) {
            OUT[(size_t)bi] = no;
            for (int t : succB_[(size_t)bi]) {
                if (!inwork[(size_t)t]) {
                    inwork[(size_t)t] = 1;
                    work.push_back(t);
                }
            }
        }
    }
    auto ins = inout_.emplace(x, std::make_pair(std::move(IN), std::move(OUT)));
    return ins.first->second;
}

std::vector<int32_t> FuncFlow::reachingBefore(int32_t x, int targetPc) const {
    // 同块捷径：块内 [st, target_pc) 有 def ⇒ 最近一个杀掉全部入口集合。
    if (x < 0 || targetPc < 0 || targetPc >= n_) return std::vector<int32_t>();
    const int bid = bidOf_[(size_t)targetPc];
    const int st = blocks_[(size_t)bid].first;
    static const std::vector<int32_t> kEmpty;
    const std::vector<int32_t>& dl =
        (dmap_.count(x) != 0) ? dmap_.find(x)->second : kEmpty;
    const size_t k = (size_t)(std::lower_bound(dl.begin(), dl.end(), targetPc) - dl.begin());
    if (k > 0) {
        const int32_t last = dl[k - 1];
        if (last >= st) return std::vector<int32_t>(1, last);
    }
    const auto& flows = slotFlow(x);
    return flows.first[(size_t)bid];
}

bool FuncFlow::reachesAt(int32_t x, int targetPc, int pc) const {
    if (x < 0 || targetPc < 0 || targetPc >= n_ || pc < 0 || pc >= n_) return false;
    const int bid = bidOf_[(size_t)targetPc];
    const int st = blocks_[(size_t)bid].first;
    static const std::vector<int32_t> kEmpty;
    const std::vector<int32_t>& dl =
        (dmap_.count(x) != 0) ? dmap_.find(x)->second : kEmpty;
    const size_t k = (size_t)(std::lower_bound(dl.begin(), dl.end(), targetPc) - dl.begin());
    if (k > 0) {
        const int32_t last = dl[k - 1];
        if (last >= st) return last == pc;
    }
    const auto& flows = slotFlow(x);
    return contains(flows.first[(size_t)bid], pc);
}

FuncFlow* Cgen::flowOf(const LirFunction& f) {
    auto it = flowCache.find(&f);
    if (it != flowCache.end()) return it->second.get();
    std::unique_ptr<FuncFlow> fl(new FuncFlow(this, &f));
    FuncFlow* raw = fl.get();
    flowCache.emplace(&f, std::move(fl));
    return raw;
}

std::vector<int32_t> Cgen::reachingDefsBefore(const LirFunction& f, int32_t x,
                                              int targetPc) {
    return flowOf(f)->reachingBefore(x, targetPc);
}

bool Cgen::defRemovedReachesRead(const LirFunction& f, int32_t x, int pc,
                                 const std::set<int>& pairPcs) {
    // 【配对守卫】x 在 pc 处的定义（融合将移除它）是否可达任何配对外的 x 读取点。
    FuncFlow* flow = flowOf(f);
    for (int p = 0; p < (int)f.instrs.size(); p++) {
        if (pairPcs.count(p) != 0) continue;
        if (!flow->roles()[(size_t)p].readsContains(x)) continue;
        if (flow->reachesAt(x, p, pc)) return true;
    }
    return false;
}

bool Cgen::isConstSlot(const LirFunction& f, int32_t slot, int depth) {
    // slot 的每个定义都是 CONST_VAL 或「从 const 槽 MOV」→ 值必为常量池对象。
    if (depth > 8 || slot < 0 || (((uint32_t)slot) & LIR_GLOBAL_BIT)) return false;
    for (int pc = 0; pc < (int)f.instrs.size(); pc++) {
        const LirInstr& i = f.instrs[(size_t)pc];
        if (i.op == LIR_CONST_VAL && i.dst == slot) continue;
        if (i.op == LIR_MOV_V && i.dst == slot) {
            if (isConstSlot(f, i.a, depth + 1)) continue;
        }
        if (rolesOf(f, pc).defsContains(slot)) return false;
    }
    return true;
}

const std::set<int32_t>& Cgen::appendEligible(const LirFunction& f) {
    // 【追加资格分析】返回可以做独占原地追加的 v 槽集合（判据见 Python 注释）。
    auto cached = appendEligibleCache.find(&f);
    if (cached != appendEligibleCache.end()) return cached->second;
    std::map<int32_t, std::vector<int>> concatPcs;
    std::map<int32_t, std::vector<int>> otherDefs;
    std::set<int32_t> escaped;
    for (int pc = 0; pc < (int)f.instrs.size(); pc++) {
        const LirInstr& i = f.instrs[(size_t)pc];
        const InstrRoles& r = rolesOf(f, pc);
        for (int32_t s : r.escapes) {
            if (s >= 0) escaped.insert(s);
        }
        std::vector<int32_t> defs = r.defs;
        if (i.op == LIR_ARITH_GEN && i.pred == 1 && i.dst >= 0 &&
            !(((uint32_t)i.dst) & LIR_GLOBAL_BIT)) {
            if (i.a == i.dst || i.b == i.dst) {
                concatPcs[i.dst].push_back(pc);
                defs.erase(std::remove(defs.begin(), defs.end(), i.dst), defs.end());
            }
        }
        if (i.op == LIR_MOV_V && i.dst >= 0 && !(((uint32_t)i.dst) & LIR_GLOBAL_BIT) &&
            i.dst != i.a && pc > 0) {
            const LirInstr& p = f.instrs[(size_t)(pc - 1)];
            if (p.op == LIR_ARITH_GEN && p.pred == 1 && p.dst == i.a &&
                (p.a == i.dst || p.b == i.dst)) {
                concatPcs[i.dst].push_back(pc);
                defs.erase(std::remove(defs.begin(), defs.end(), i.dst), defs.end());
            }
        }
        for (int32_t s : defs) {
            if (s >= 0 && !(((uint32_t)s) & LIR_GLOBAL_BIT)) otherDefs[s].push_back(pc);
        }
    }
    const auto constProvenance = [&](int opc) {
        const LirInstr& pi = f.instrs[(size_t)opc];
        if (pi.op == LIR_CONST_VAL) return true;
        if (pi.op == LIR_MOV_V && isConstSlot(f, pi.a)) return true;
        return false;
    };
    std::set<int32_t> elig;
    for (const auto& kv : concatPcs) {
        const int32_t s = kv.first;
        const std::vector<int>& pcs = kv.second;
        if (escaped.count(s) != 0 || pcs.empty()) continue;
        if (isUpvalSlot(s)) continue;  // 捕获槽：一票否决
        const std::set<int> cset(pcs.begin(), pcs.end());
        bool ok = true;
        for (int c : pcs) {
            const std::vector<int32_t> reach = reachingDefsBefore(f, s, c);
            for (int32_t o : reach) {
                if (cset.count((int)o) != 0) continue;
                const auto od = otherDefs.find(s);
                if (od != otherDefs.end() &&
                    std::find(od->second.begin(), od->second.end(), (int)o) !=
                        od->second.end() &&
                    constProvenance((int)o)) {
                    continue;
                }
                ok = false;
                break;
            }
            if (!ok) break;
        }
        if (ok) elig.insert(s);
    }
    auto inserted = appendEligibleCache.insert_or_assign(&f, std::move(elig));
    return inserted.first->second;
}

// ---------------------------------------------------------------- 比较融合判定

bool Cgen::cmpFusable(const LirFunction& f, int cmpPc, int32_t vd) {
    const std::pair<const LirFunction*, int> key(&f, cmpPc);
    auto it = fusableCache.find(key);
    if (it != fusableCache.end()) return it->second;
    const bool ok = cmpFusableUncached(f, cmpPc, vd);
    fusableCache.emplace(key, ok);
    return ok;
}

bool Cgen::cmpFusableUncached(const LirFunction& f, int cmpPc, int32_t vd) {
    if (vd < 0 || (((uint32_t)vd) & LIR_GLOBAL_BIT) || isUpvalSlot(vd)) return false;
    const std::vector<LirInstr>& ins = f.instrs;
    const int n = (int)ins.size();
    if (!(0 <= cmpPc && cmpPc < n) || ins[(size_t)cmpPc].dst != vd) return false;
    // 读取点（排除紧邻本 CMP 的那条分支）
    std::vector<int> reads;
    {
        std::vector<int32_t> uv;
        for (int upc = 0; upc < n; upc++) {
            if ((upc == cmpPc + 1) &&
                (ins[(size_t)upc].op == LIR_BR_IF_NOT || ins[(size_t)upc].op == LIR_BR_IF)) {
                continue;
            }
            const SlotOps ops = slotOps(ins[(size_t)upc]);
            if (std::find(ops.useV.begin(), ops.useV.end(), vd) != ops.useV.end()) {
                reads.push_back(upc);
            }
        }
    }
    if (reads.empty()) return true;
    std::vector<std::pair<int, int>> blocks;
    std::vector<int32_t> bidOf;
    std::vector<std::vector<int32_t>> succs;
    cfgBlocks(f, &blocks, &bidOf, &succs);
    const int nb = (int)blocks.size();
    std::vector<int> gen((size_t)nb, -1);
    std::vector<std::vector<int32_t>> succB((size_t)nb);
    for (int bi = 0; bi < nb; bi++) {
        const int st = blocks[(size_t)bi].first;
        const int en = blocks[(size_t)bi].second;
        for (int p = st; p < en; p++) {
            if (rolesOf(f, p).defsContains(vd)) gen[(size_t)bi] = p;
        }
        const int p = en - 1;
        for (int32_t t : succs[(size_t)p]) {
            if (t >= 0 && t < n) pushUnique(&succB[(size_t)bi], bidOf[(size_t)t]);
        }
    }
    std::vector<std::vector<int32_t>> preds((size_t)nb);
    for (int bi = 0; bi < nb; bi++) {
        for (int32_t t : succB[(size_t)bi]) pushUnique(&preds[(size_t)t], bi);
    }
    std::vector<std::vector<int32_t>> IN((size_t)nb), OUT((size_t)nb);
    bool changed = true;
    while (changed) {
        changed = false;
        for (int bi = 0; bi < nb; bi++) {
            std::vector<int32_t> ni;
            for (int32_t q : preds[(size_t)bi]) ni = mergeSorted(ni, OUT[(size_t)q]);
            std::vector<int32_t> no = (gen[(size_t)bi] >= 0)
                                          ? std::vector<int32_t>(1, gen[(size_t)bi])
                                          : ni;
            if (IN[(size_t)bi] != ni || OUT[(size_t)bi] != no) {
                IN[(size_t)bi] = ni;
                OUT[(size_t)bi] = no;
                changed = true;
            }
        }
    }
    // 逐读取点判定：reach(upc) = IN[块] 若 [st,upc) 无 def；否则 = 块内最后一个 def。
    std::vector<int> defsPcs;
    for (int p = 0; p < n; p++) {
        if (rolesOf(f, p).defsContains(vd)) defsPcs.push_back(p);
    }
    for (int upc : reads) {
        const int b = bidOf[(size_t)upc];
        const int st = blocks[(size_t)b].first;
        const size_t k = (size_t)(std::lower_bound(defsPcs.begin(), defsPcs.end(), upc) -
                                  defsPcs.begin());
        if (k > 0 && defsPcs[k - 1] >= st) {
            if (cmpPc == defsPcs[k - 1]) return false;
        } else {
            if (contains(IN[(size_t)b], cmpPc)) return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------- 常量键折叠

std::string Cgen::constKeyHash(int32_t slot, bool* folded) {
    // E3：`d["alpha"]` 的键是编译期常量 → 哈希字面量（只折叠纯 ASCII 常量）。
    *folded = false;
    if (!doConstKey) return std::string();
    const LirFunction* f = curF;
    if (f == nullptr || slot < 0 || (((uint32_t)slot) & LIR_GLOBAL_BIT)) {
        return std::string();
    }
    std::set<int32_t> ids;
    for (int32_t dp : reachingDefsBefore(*f, slot, curPc)) {
        const LirInstr& ins = f->instrs[(size_t)dp];
        if (ins.op == LIR_CONST_VAL && ins.dst == slot) {
            ids.insert(ins.a);
        } else {
            return std::string();
        }
    }
    if (ids.size() != 1) return std::string();
    const int32_t idx = *ids.begin();
    if (!(0 <= idx && idx < (int)consts.size())) return std::string();
    const LirConstVal& cv = consts[(size_t)idx];
    if (cv.kind != LirConstVal::Kind::Str || cv.s.empty()) return std::string();
    for (char ch : cv.s) {
        if ((unsigned char)ch > 127) return std::string();  // 非 ASCII：不折叠
    }
    nConstKey += 1;
    *folded = true;
    return cHashLiteral(qotrtHash64(cv.s));
}

std::string Cgen::keyhashExpr(int32_t slot, const std::string& rx) {
    (void)rx;
    bool folded = false;
    const std::string lit = constKeyHash(slot, &folded);
    if (!folded) return fmtQotc("qotrt_vhash(%s)", va(slot).c_str());
    return lit + " /*constkey*/";
}

}  // namespace qotc
