#include "qotc/lir2.h"

#include <algorithm>
#include <deque>
#include <unordered_set>

#include "qotc/common.h"

namespace qotc {

void cfgFail(const std::string& msg) {
    throw CompileError(Diag{4005, Level::Error, "LIR2: " + msg, "", 0, 0, ""});
}

namespace {

bool inVec(const std::vector<int>& v, int x) {
    return std::find(v.begin(), v.end(), x) != v.end();
}

void pushUnique(std::vector<int>& v, int x) {
    if (!inVec(v, x)) v.push_back(x);
}

}  // namespace

bool isTerminator(uint8_t op) {
    return op == LIR_JMP || op == LIR_BR_IF_NOT || op == LIR_BR_IF || op == LIR_BR_F ||
           op == LIR_RET_V || op == LIR_RET_F || op == LIR_STOP || op == LIR_THROW;
}

bool isBranch(uint8_t op) {
    return op == LIR_JMP || op == LIR_BR_IF_NOT || op == LIR_BR_IF || op == LIR_BR_F;
}

// ---- slot_ops 的四个字段查询（唯一真相源；slot_ops 自身由此拼装）----
// defV/defF 全表至多 1 个（实证不变量），用 O(1) 出口；use 用调用方缓冲。
bool defVOf(const LirInstr& i, int32_t* out) {
    switch (i.op) {
        case LIR_CONST_VAL:
        case LIR_STORE_F64:
        case LIR_MOV_V:
        case LIR_CMP_F:
        case LIR_ARITH_GEN:
        case LIR_UNARY_GEN:
        case LIR_CALL_USER:
        case LIR_CALL_BUILTIN:
        case LIR_CALL_MODULE:
        case LIR_CALL_DYNAMIC:
        case LIR_FIELD_GET:
        case LIR_CALL_OMETHOD:
        case LIR_INDEX_GET:
        case LIR_MAKE_ARRAY:
        case LIR_MAKE_DICT:
        case LIR_REQUIRE:
        case LIR_THROWVAL:
        case LIR_ENV_NEW:
        case LIR_MAKE_CLOSURE:
            *out = i.dst;
            return true;
        default:
            return false;
    }
}

bool defFOf(const LirInstr& i, int32_t* out) {
    switch (i.op) {
        case LIR_CONST_F64:
        case LIR_LOAD_F64:
        case LIR_MOV_F:
        case LIR_ADD_F:
        case LIR_SUB_F:
        case LIR_MUL_F:
        case LIR_DIV_F:
        case LIR_MOD_F:
        case LIR_POW_F:
        case LIR_NEG_F:
            *out = i.dst;
            return true;
        default:
            return false;
    }
}

void collectUseV(const LirInstr& i, std::vector<int32_t>* out) {
    out->clear();
    switch (i.op) {
        // 读取 a
        case LIR_LOAD_F64:
        case LIR_MOV_V:
        case LIR_BR_IF_NOT:
        case LIR_BR_IF:
        case LIR_RET_V:
        case LIR_UNARY_GEN:
        case LIR_FIELD_GET:
        case LIR_THROW:
            out->push_back(i.a);
            return;
        // 读取 a,b
        case LIR_ARITH_GEN:
        case LIR_INDEX_GET:
            out->push_back(i.a);
            out->push_back(i.b);
            return;
        // 读取 a,c（b 是未用哨兵）
        case LIR_FIELD_SET:
            out->push_back(i.a);
            out->push_back(i.c);
            return;
        // 读取 a,b,c
        case LIR_INDEX_SET:
            out->push_back(i.a);
            out->push_back(i.b);
            out->push_back(i.c);
            return;
        // 读取 a + args
        case LIR_CALL_DYNAMIC:
            out->push_back(i.a);
            out->insert(out->end(), i.args.begin(), i.args.end());
            return;
        // 读取 args
        case LIR_CALL_USER:
        case LIR_CALL_BUILTIN:
        case LIR_CALL_MODULE:
        case LIR_CALL_OMETHOD:
        case LIR_MAKE_ARRAY:
        case LIR_MAKE_DICT:
        case LIR_GUARD_NUM:
        case LIR_GUARD_TYPE:
            out->insert(out->end(), i.args.begin(), i.args.end());
            return;
        case LIR_MAKE_CLOSURE:
            if (i.a >= 0) out->push_back(i.a);
            return;
        // 不读 v 槽（REQUIRE 只写 dst；漏它 = 中端自检报"未知 LIR op 30"）
        case LIR_CONST_F64:
        case LIR_CONST_VAL:
        case LIR_STORE_F64:
        case LIR_MOV_F:
        case LIR_REQUIRE:
        case LIR_ADD_F:
        case LIR_SUB_F:
        case LIR_MUL_F:
        case LIR_DIV_F:
        case LIR_MOD_F:
        case LIR_POW_F:
        case LIR_CMP_F:
        case LIR_NEG_F:
        case LIR_BR_F:
        case LIR_JMP:
        case LIR_RET_F:
        case LIR_TRY_PUSH:
        case LIR_TRY_POP:
        case LIR_THROWVAL:
        case LIR_ENV_NEW:
        case LIR_STOP:
        case LIR_NOP:
        case LIR_ARENA_PUSH:
        case LIR_ARENA_RESET:
            return;
        default:
            cfgFail("slot_ops: 未知 LIR op " + std::to_string((int)i.op));
    }
}

void collectUseF(const LirInstr& i, std::vector<int32_t>* out) {
    out->clear();
    switch (i.op) {
        // 读取 a
        case LIR_MOV_F:
        case LIR_STORE_F64:
        case LIR_NEG_F:
        case LIR_BR_F:
        case LIR_RET_F:
            out->push_back(i.a);
            return;
        // 读取 a,b
        case LIR_ADD_F:
        case LIR_SUB_F:
        case LIR_MUL_F:
        case LIR_DIV_F:
        case LIR_MOD_F:
        case LIR_POW_F:
        case LIR_CMP_F:
            out->push_back(i.a);
            out->push_back(i.b);
            return;
        // 不读 f 槽
        case LIR_CONST_F64:
        case LIR_CONST_VAL:
        case LIR_LOAD_F64:
        case LIR_MOV_V:
        case LIR_ARITH_GEN:
        case LIR_UNARY_GEN:
        case LIR_BR_IF_NOT:
        case LIR_BR_IF:
        case LIR_JMP:
        case LIR_RET_V:
        case LIR_CALL_USER:
        case LIR_CALL_BUILTIN:
        case LIR_CALL_MODULE:
        case LIR_CALL_DYNAMIC:
        case LIR_FIELD_GET:
        case LIR_FIELD_SET:
        case LIR_CALL_OMETHOD:
        case LIR_INDEX_GET:
        case LIR_INDEX_SET:
        case LIR_MAKE_ARRAY:
        case LIR_MAKE_DICT:
        case LIR_REQUIRE:
        case LIR_GUARD_NUM:
        case LIR_GUARD_TYPE:
        case LIR_THROW:
        case LIR_TRY_PUSH:
        case LIR_TRY_POP:
        case LIR_THROWVAL:
        case LIR_ENV_NEW:
        case LIR_MAKE_CLOSURE:
        case LIR_STOP:
        case LIR_NOP:
        case LIR_ARENA_PUSH:
        case LIR_ARENA_RESET:
            return;
        default:
            cfgFail("slot_ops: 未知 LIR op " + std::to_string((int)i.op));
    }
}

SlotOps slotOps(const LirInstr& i) {
    SlotOps s;
    int32_t x = 0;
    if (defVOf(i, &x)) s.defV.push_back(x);
    if (defFOf(i, &x)) s.defF.push_back(x);
    collectUseV(i, &s.useV);
    collectUseF(i, &s.useF);
    return s;
}

bool isGlobalSlot(int32_t slot) {
    return slot >= 0 && ((uint32_t)slot & LIR_GLOBAL_BIT) != 0;
}

int replaceVuse(LirInstr& i, int32_t x, int32_t y) {
    int n = 0;
    const uint8_t op = i.op;
    const bool useA = op == LIR_LOAD_F64 || op == LIR_MOV_V || op == LIR_BR_IF_NOT ||
                      op == LIR_BR_IF || op == LIR_RET_V || op == LIR_UNARY_GEN ||
                      op == LIR_THROW || op == LIR_MAKE_CLOSURE || op == LIR_FIELD_GET;
    const bool useAB = op == LIR_ARITH_GEN || op == LIR_INDEX_GET;
    const bool useABC = op == LIR_INDEX_SET;
    const bool useAC = op == LIR_FIELD_SET;
    const bool useArgs = op == LIR_CALL_USER || op == LIR_CALL_BUILTIN ||
                         op == LIR_CALL_MODULE || op == LIR_MAKE_ARRAY ||
                         op == LIR_MAKE_DICT || op == LIR_CALL_OMETHOD;
    const bool useAArgs = op == LIR_CALL_DYNAMIC;
    const bool useArgsOnly = op == LIR_GUARD_NUM || op == LIR_GUARD_TYPE;

    if (useA) {
        if (i.a == x) {
            i.a = y;
            n++;
        }
    } else if (useAB) {
        if (i.a == x) {
            i.a = y;
            n++;
        }
        if (i.b == x) {
            i.b = y;
            n++;
        }
    } else if (useABC) {
        if (i.a == x) {
            i.a = y;
            n++;
        }
        if (i.b == x) {
            i.b = y;
            n++;
        }
        if (i.c == x) {
            i.c = y;
            n++;
        }
    } else if (useAC) {
        if (i.a == x) {
            i.a = y;
            n++;
        }
        if (i.c == x) {
            i.c = y;
            n++;
        }
    } else if (useAArgs) {
        if (i.a == x) {
            i.a = y;
            n++;
        }
        for (int32_t& s : i.args) {
            if (s == x) {
                s = y;
                n++;
            }
        }
    } else if (useArgs || useArgsOnly) {
        for (int32_t& s : i.args) {
            if (s == x) {
                s = y;
                n++;
            }
        }
    }
    return n;
}

void renameInstr(LirInstr& i, const std::map<int32_t, int32_t>& vmap,
                 const std::map<int32_t, int32_t>& fmap,
                 const std::map<int32_t, int32_t>* nmap) {
    auto rv = [&](int32_t s) {
        auto it = vmap.find(s);
        return it == vmap.end() ? s : it->second;
    };
    auto rf = [&](int32_t s) {
        auto it = fmap.find(s);
        return it == fmap.end() ? s : it->second;
    };
    const uint8_t op = i.op;
    switch (op) {
        case LIR_CONST_F64: i.dst = rf(i.dst); break;
        case LIR_CONST_VAL: i.dst = rv(i.dst); break;
        case LIR_LOAD_F64:
            i.dst = rf(i.dst);
            i.a = rv(i.a);
            break;
        case LIR_STORE_F64:
            i.dst = rv(i.dst);
            i.a = rf(i.a);
            break;
        case LIR_MOV_V:
            i.dst = rv(i.dst);
            i.a = rv(i.a);
            break;
        case LIR_MOV_F:
            i.dst = rf(i.dst);
            i.a = rf(i.a);
            break;
        case LIR_ADD_F:
        case LIR_SUB_F:
        case LIR_MUL_F:
        case LIR_DIV_F:
        case LIR_MOD_F:
        case LIR_POW_F:
            i.dst = rf(i.dst);
            i.a = rf(i.a);
            i.b = rf(i.b);
            break;
        case LIR_CMP_F:
            i.dst = rv(i.dst);
            i.a = rf(i.a);
            i.b = rf(i.b);
            break;
        case LIR_NEG_F:
            i.dst = rf(i.dst);
            i.a = rf(i.a);
            break;
        case LIR_ARITH_GEN:
            i.dst = rv(i.dst);
            i.a = rv(i.a);
            i.b = rv(i.b);
            break;
        case LIR_UNARY_GEN:
            i.dst = rv(i.dst);
            i.a = rv(i.a);
            break;
        case LIR_BR_IF_NOT:
        case LIR_BR_IF:
        case LIR_RET_V: i.a = rv(i.a); break;
        case LIR_BR_F:
        case LIR_RET_F: i.a = rf(i.a); break;
        case LIR_CALL_USER:
        case LIR_CALL_BUILTIN:
        case LIR_CALL_MODULE: {
            i.dst = rv(i.dst);
            for (int32_t& s : i.args) s = rv(s);
            const int32_t idx = op == LIR_CALL_USER ? i.func_idx : i.name_idx;
            int32_t nw = idx;
            if (nmap) {
                auto it = nmap->find(idx);
                if (it != nmap->end()) nw = it->second;
            }
            if (op == LIR_CALL_USER) {
                i.func_idx = nw;
            } else {
                i.name_idx = nw;
            }
            break;
        }
        case LIR_CALL_DYNAMIC:
            i.dst = rv(i.dst);
            i.a = rv(i.a);
            for (int32_t& s : i.args) s = rv(s);
            break;
        case LIR_INDEX_GET:
            i.dst = rv(i.dst);
            i.a = rv(i.a);
            i.b = rv(i.b);
            break;
        case LIR_INDEX_SET:
            i.a = rv(i.a);
            i.b = rv(i.b);
            i.c = rv(i.c);
            break;
        case LIR_FIELD_GET:
            i.dst = rv(i.dst);
            i.a = rv(i.a);
            break;
        case LIR_FIELD_SET:
            i.a = rv(i.a);
            i.c = rv(i.c);
            break;
        case LIR_CALL_OMETHOD:
            i.dst = rv(i.dst);
            for (int32_t& s : i.args) s = rv(s);
            if (nmap) {
                auto it = nmap->find(i.name_idx);
                if (it != nmap->end()) i.name_idx = it->second;
            }
            break;
        case LIR_MAKE_ARRAY:
        case LIR_MAKE_DICT:
            i.dst = rv(i.dst);
            for (int32_t& s : i.args) s = rv(s);
            break;
        case LIR_REQUIRE: i.dst = rv(i.dst); break;
        case LIR_GUARD_NUM:
        case LIR_GUARD_TYPE:
            for (int32_t& s : i.args) s = rv(s);
            break;
        case LIR_THROW: i.a = rv(i.a); break;
        case LIR_THROWVAL: i.dst = rv(i.dst); break;
        case LIR_ENV_NEW: i.dst = rv(i.dst); break;
        case LIR_JMP:
        case LIR_STOP:
        case LIR_NOP:
        case LIR_TRY_PUSH:
        case LIR_TRY_POP:
        case LIR_ARENA_PUSH:
        case LIR_ARENA_RESET: break;
        default:
            cfgFail("rename_instr: 未知 LIR op " + std::to_string((int)op));
    }
}

LirInstr cloneInstr(const LirInstr& i) {
    LirInstr c = i;
    c.args = i.args;
    return c;
}

// ---------------------------------------------------------------- Block

std::vector<const LirInstr*> Block::allInstrs() const {
    std::vector<const LirInstr*> out;
    out.reserve(instrs.size() + 1);
    for (const LirInstr& i : instrs) out.push_back(&i);
    if (hasTerm) out.push_back(&term);
    return out;
}

std::vector<LirInstr*> Block::allInstrsMut() {
    std::vector<LirInstr*> out;
    out.reserve(instrs.size() + 1);
    for (LirInstr& i : instrs) out.push_back(&i);
    if (hasTerm) out.push_back(&term);
    return out;
}

// ---------------------------------------------------------------- Func2

void Func2::adopt(const LirFunction& f) {
    name = f.name;
    kind = f.kind;
    nSlotsV = f.n_slots_v;
    nSlotsF = f.n_slots_f;
    nBindSlots = f.n_bind_slots;
    reqNames = f.req_names;
    nameTable = f.name_table;
    slotForms = f.slot_forms;
    entryGuards = f.entry_guards;
}

int Func2::newBlock() {
    Block b;
    b.id = (int)blocks.size();
    blocks.push_back(std::move(b));
    return blocks.back().id;
}

void Func2::link(int blkId, int succId) {
    pushUnique(blocks[(size_t)blkId].succs, succId);
    pushUnique(blocks[(size_t)succId].preds, blkId);
}

void Func2::unlink(int blkId, int succId) {
    std::vector<int>& sc = blocks[(size_t)blkId].succs;
    auto it = std::find(sc.begin(), sc.end(), succId);
    if (it != sc.end()) sc.erase(it);
    if (succId >= 0 && succId < (int)blocks.size()) {
        std::vector<int>& pr = blocks[(size_t)succId].preds;
        auto p = std::find(pr.begin(), pr.end(), blkId);
        if (p != pr.end()) pr.erase(p);
    }
}

void Func2::retarget(int blkId, int oldSuccId, int newSuccId) {
    if (!inVec(blocks[(size_t)blkId].succs, oldSuccId)) {
        cfgFail("retarget: B" + std::to_string(blkId) + " 无后继 B" +
                std::to_string(oldSuccId));
    }
    if (oldSuccId == newSuccId) return;
    unlink(blkId, oldSuccId);
    Block& blk = blocks[(size_t)blkId];
    if (blk.hasTerm && isBranch(blk.term.op)) blk.term.target = newSuccId;
    link(blkId, newSuccId);
}

int Func2::splitEdge(int blkId, int succId) {
    const int midId = newBlock();
    retarget(blkId, succId, midId);
    blocks[(size_t)midId].hasTerm = true;
    blocks[(size_t)midId].term = LirInstr(LIR_JMP);
    blocks[(size_t)midId].term.target = succId;
    link(midId, succId);
    return midId;
}

void Func2::rebuildCfg() {
    for (Block& b : blocks) {
        b.succs.clear();
        b.preds.clear();
    }
    for (Block& b : blocks) {
        for (const LirInstr& i : b.instrs) {
            if (i.op == LIR_GUARD_NUM || i.op == LIR_GUARD_TYPE || i.op == LIR_TRY_PUSH) {
                link(b.id, i.target);
            }
        }
        if (b.hasTerm && isBranch(b.term.op)) link(b.id, b.term.target);
        if (b.ft >= 0) link(b.id, b.ft);
    }
}

int Func2::instrCount() const {
    int n = 0;
    for (const Block& b : blocks) n += (int)b.instrs.size() + (b.hasTerm ? 1 : 0);
    return n;
}

std::set<int> Func2::reachable() {
    std::set<int> seen;
    std::vector<int> stack{entry};
    while (!stack.empty()) {
        const int bid = stack.back();
        stack.pop_back();
        if (seen.count(bid)) continue;
        seen.insert(bid);
        for (int s : blocks[(size_t)bid].succs) {
            if (!seen.count(s)) stack.push_back(s);
        }
    }
    return seen;
}

std::vector<int> Func2::rpo() {
    std::vector<int> post;
    std::set<int> seen;
    std::vector<std::pair<int, size_t>> stack;
    stack.emplace_back(entry, (size_t)0);
    while (!stack.empty()) {
        int bid = stack.back().first;
        size_t ci = stack.back().second;
        Block& b = blocks[(size_t)bid];
        if (ci == 0 && !seen.count(bid)) seen.insert(bid);
        if (ci < b.succs.size()) {
            stack.back().second = ci + 1;
            const int ns = b.succs[ci];
            if (!seen.count(ns)) stack.emplace_back(ns, (size_t)0);
        } else {
            post.push_back(bid);
            stack.pop_back();
        }
    }
    std::reverse(post.begin(), post.end());
    for (const Block& b : blocks) {
        if (!seen.count(b.id)) post.push_back(b.id);
    }
    return post;
}

std::map<int, int> Func2::computeIdom() {
    const std::vector<int> order = rpo();
    std::map<int, int> idx;
    for (size_t k = 0; k < order.size(); k++) idx[order[k]] = (int)k;
    std::map<int, int> idom;
    idom[entry] = entry;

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
            if (bid == entry) continue;
            bool have = false;
            int nw = -1;
            for (int p : blocks[(size_t)bid].preds) {
                if (!idom.count(p)) continue;
                if (p == bid) continue;
                nw = have ? intersect(p, nw) : p;
                have = true;
            }
            if (have) {
                auto it = idom.find(bid);
                if (it == idom.end() || it->second != nw) {
                    idom[bid] = nw;
                    changed = true;
                }
            }
        }
    }
    return idom;
}

bool Func2::dominates(const std::map<int, int>& idom, int a, int b) const {
    if (a == b) return true;
    int cur = b;
    while (idom.count(cur) && cur != idom.at(cur)) {
        cur = idom.at(cur);
        if (cur == a) return true;
    }
    return cur == a;
}

void Func2::computeLiveness(std::map<int, std::set<int32_t>>* liveIn,
                            std::map<int, std::set<int32_t>>* liveOut) {
    std::map<int, std::set<int32_t>> use, dfn;
    for (Block& b : blocks) {
        std::set<int32_t> u, d;
        for (const LirInstr* i : b.allInstrs()) {
            const SlotOps so = slotOps(*i);
            for (int32_t s : so.defV) {
                if (s >= 0) d.insert(s);
            }
            for (int32_t s : so.useV) {
                if (s >= 0 && !d.count(s)) u.insert(s);
            }
        }
        use[b.id] = u;
        dfn[b.id] = d;
    }
    liveIn->clear();
    liveOut->clear();
    for (const Block& b : blocks) {
        (*liveIn)[b.id] = std::set<int32_t>();
        (*liveOut)[b.id] = std::set<int32_t>();
    }
    const std::vector<int> order = rpo();
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto rit = order.rbegin(); rit != order.rend(); ++rit) {
            const int bid = *rit;
            std::set<int32_t> lo;
            for (int s : blocks[(size_t)bid].succs) {
                const std::set<int32_t>& li = (*liveIn)[s];
                lo.insert(li.begin(), li.end());
            }
            std::set<int32_t> li = use[bid];
            for (int32_t s : lo) {
                if (!dfn[bid].count(s)) li.insert(s);
            }
            if (li != (*liveIn)[bid] || lo != (*liveOut)[bid]) {
                (*liveIn)[bid] = li;
                (*liveOut)[bid] = lo;
                changed = true;
            }
        }
    }
}

std::vector<std::pair<int, int>> Func2::backEdges(const std::map<int, int>& idom) const {
    std::vector<std::pair<int, int>> out;
    for (const Block& b : blocks) {
        for (int s : b.succs) {
            if (dominates(idom, s, b.id)) out.emplace_back(b.id, s);
        }
    }
    return out;
}

std::vector<Loop> Func2::naturalLoops(const std::map<int, int>& idom) {
    std::vector<Loop> loops;
    for (const auto& be : backEdges(idom)) {
        const int tail = be.first, header = be.second;
        Loop lp;
        lp.header = header;
        lp.body.insert(header);
        std::vector<int> stack{tail};
        while (!stack.empty()) {
            const int n = stack.back();
            stack.pop_back();
            if (lp.body.count(n)) continue;
            lp.body.insert(n);
            for (int p : blocks[(size_t)n].preds) {
                if (!lp.body.count(p)) stack.push_back(p);
            }
        }
        lp.backEdges.emplace_back(tail, header);
        loops.push_back(std::move(lp));
    }
    // 合并共享同一 header 的回边
    std::map<int, size_t> merged;
    std::vector<Loop> uniq;
    for (Loop& lp : loops) {
        auto it = merged.find(lp.header);
        if (it == merged.end()) {
            merged[lp.header] = uniq.size();
            uniq.push_back(std::move(lp));
        } else {
            Loop& m = uniq[it->second];
            m.body.insert(lp.body.begin(), lp.body.end());
            m.backEdges.insert(m.backEdges.end(), lp.backEdges.begin(), lp.backEdges.end());
        }
    }
    for (Loop& lp : uniq) {
        lp.parent = -1;
        for (size_t k = 0; k < uniq.size(); k++) {
            if (&uniq[k] == &lp) continue;
            const std::set<int>& big = uniq[k].body;
            if (lp.body.size() < big.size() &&
                std::includes(big.begin(), big.end(), lp.body.begin(), lp.body.end())) {
                lp.parent = (int)k;
                break;
            }
        }
    }
    return uniq;
}

std::vector<std::pair<int, int>> Func2::loopExits(const Loop& lp) const {
    std::vector<std::pair<int, int>> out;
    for (int bid : lp.body) {  // std::set 升序 = Python sorted(lp.body)
        for (int s : blocks[(size_t)bid].succs) {
            if (!lp.body.count(s)) out.emplace_back(bid, s);
        }
    }
    return out;
}

std::vector<std::pair<int, int>> Func2::loopEntries(const Loop& lp) const {
    std::vector<std::pair<int, int>> out;
    for (int p : blocks[(size_t)lp.header].preds) {
        if (!lp.body.count(p)) out.emplace_back(p, lp.header);
    }
    return out;
}

std::string Func2::dump() const {
    std::string out;
    char head[256];
    std::snprintf(head, sizeof(head), "=== v2 %s (%s) blocks=%d slotsV=%d slotsF=%d ===",
                  name.empty() ? "<main>" : name.c_str(), kind.c_str(), (int)blocks.size(),
                  nSlotsV, nSlotsF);
    out += head;
    for (const Block& b : blocks) {
        out += "\nB" + std::to_string(b.id) + ": preds=";
        out += "[";
        for (size_t k = 0; k < b.preds.size(); k++) {
            if (k) out += ", ";
            out += std::to_string(b.preds[k]);
        }
        out += "] succs=[";
        for (size_t k = 0; k < b.succs.size(); k++) {
            if (k) out += ", ";
            out += std::to_string(b.succs[k]);
        }
        out += "]";
        for (const LirInstr& i : b.instrs) out += "\n     LirInstr(" + lirInstrText(i) + ")";
        if (b.hasTerm) out += "\n   T LirInstr(" + lirInstrText(b.term) + ")";
    }
    return out;
}

// ---------------------------------------------------------------- v1 ⇄ v2

Func2 fromV1(const LirFunction& f) {
    Func2 f2(f);
    const int n = (int)f.instrs.size();
    if (n == 0) {
        const int bid = f2.newBlock();
        f2.blocks[(size_t)bid].hasTerm = true;
        f2.blocks[(size_t)bid].term = LirInstr(LIR_STOP);
        return f2;
    }

    std::set<int> leaders;
    leaders.insert(0);
    for (int pc = 0; pc < n; pc++) {
        const LirInstr& i = f.instrs[(size_t)pc];
        if (isBranch(i.op) || i.op == LIR_GUARD_NUM || i.op == LIR_GUARD_TYPE ||
            i.op == LIR_TRY_PUSH) {
            leaders.insert(i.target);
            if (isBranch(i.op) && pc + 1 < n) leaders.insert(pc + 1);
        } else if (i.op == LIR_RET_V || i.op == LIR_RET_F || i.op == LIR_STOP) {
            if (pc + 1 < n) leaders.insert(pc + 1);
        }
    }
    std::vector<int> starts;
    for (int x : leaders) {
        if (x >= 0 && x < n) starts.push_back(x);
    }
    std::sort(starts.begin(), starts.end());
    std::map<int, int> startOf;
    for (size_t k = 0; k < starts.size(); k++) startOf[starts[k]] = (int)k;

    struct Proto {
        std::vector<LirInstr> body;
        bool hasTerm = false;
        LirInstr term;
    };
    std::vector<Proto> protos;
    for (size_t k = 0; k < starts.size(); k++) {
        const int s = starts[k];
        const int end = (k + 1 < starts.size()) ? starts[k + 1] : n;
        Proto p;
        for (int pc = s; pc < end; pc++) p.body.push_back(cloneInstr(f.instrs[(size_t)pc]));
        if (!p.body.empty() && isTerminator(p.body.back().op)) {
            p.term = p.body.back();
            p.hasTerm = true;
            p.body.pop_back();
        }
        protos.push_back(std::move(p));
    }

    std::vector<std::pair<int, int>> ids;  // (block, ft or -1)
    for (const Proto& p : protos) {
        const int bid = f2.newBlock();
        int ft = -1;
        if (p.hasTerm && (p.term.op == LIR_BR_IF_NOT || p.term.op == LIR_BR_IF ||
                          p.term.op == LIR_BR_F)) {
            ft = f2.newBlock();
        }
        if (ft >= 0) f2.blocks[(size_t)bid].ft = ft;
        ids.emplace_back(bid, ft);
    }

    for (size_t k = 0; k < protos.size(); k++) {
        Block& b = f2.blocks[(size_t)ids[k].first];
        b.instrs = protos[k].body;
        const int ftId = ids[k].second;
        const bool hasNext = k + 1 < protos.size();
        const int nxtId = hasNext ? ids[k + 1].first : -1;
        if (!protos[k].hasTerm) {
            b.hasTerm = true;
            if (nxtId >= 0) {
                b.term = LirInstr(LIR_JMP);
                b.term.target = nxtId;
            } else {
                b.term = LirInstr(LIR_STOP);
            }
        } else if (isBranch(protos[k].term.op)) {
            b.hasTerm = true;
            b.term = LirInstr(protos[k].term.op);
            b.term.a = protos[k].term.a;
            b.term.target = ids[(size_t)startOf[protos[k].term.target]].first;
            if (ftId >= 0) {
                Block& fb = f2.blocks[(size_t)ftId];
                fb.hasTerm = true;
                if (nxtId >= 0) {
                    fb.term = LirInstr(LIR_JMP);
                    fb.term.target = nxtId;
                } else {
                    fb.term = LirInstr(LIR_STOP);
                }
            }
        } else {
            b.hasTerm = true;
            b.term = protos[k].term;
            if (ftId >= 0) {
                Block& fb = f2.blocks[(size_t)ftId];
                fb.hasTerm = true;
                fb.term = LirInstr(LIR_STOP);
            }
        }
    }

    for (size_t k = 0; k < protos.size(); k++) {
        for (LirInstr& i : f2.blocks[(size_t)ids[k].first].instrs) {
            if (i.op == LIR_GUARD_NUM || i.op == LIR_GUARD_TYPE || i.op == LIR_TRY_PUSH) {
                i.target = ids[(size_t)startOf[i.target]].first;
            }
        }
    }
    f2.rebuildCfg();
    return f2;
}

std::vector<int> layoutOrder(Func2& f2) {
    std::vector<int> order;
    std::set<int> seen;

    auto place = [&](int bid) {
        if (seen.count(bid)) return;
        seen.insert(bid);
        order.push_back(bid);
        const int ft = f2.blocks[(size_t)bid].ft;
        if (ft >= 0 && !seen.count(ft)) {
            seen.insert(ft);
            order.push_back(ft);
        }
    };

    auto sweep = [&](std::vector<int> roots) {
        std::deque<int> q(roots.begin(), roots.end());
        while (!q.empty()) {
            const int bid = q.front();
            q.pop_front();
            place(bid);
            for (int s : f2.blocks[(size_t)bid].succs) {
                if (!seen.count(s)) q.push_back(s);
            }
        }
    };

    sweep({f2.entry});
    for (const Block& b : f2.blocks) {
        if (!seen.count(b.id)) sweep({b.id});
    }
    for (int bid : order) {
        const int ft = f2.blocks[(size_t)bid].ft;
        if (ft < 0) continue;
        auto it = std::find(order.begin(), order.end(), bid);
        const size_t k = (size_t)(it - order.begin());
        if (k + 1 >= order.size() || order[k + 1] != ft) {
            cfgFail("布局: B" + std::to_string(bid) + " 的落下块 B" + std::to_string(ft) +
                    " 未紧随其后");
        }
    }
    return order;
}

void toV1(Func2& f2, LirFunction* f) {
    const std::vector<int> order = layoutOrder(f2);
    // 顺序敏感：Python 的 out 里存的是**指令引用**，所以「先算 start → 再回写
    // target」对 out 可见；C++ 存值拷贝会丢掉回写，必须回写完再拼 out。
    std::map<int, int> start;
    int cursor = 0;
    for (int bid : order) {
        const Block& b = f2.blocks[(size_t)bid];
        start[b.id] = cursor;
        cursor += (int)b.instrs.size() + (b.hasTerm ? 1 : 0);
    }
    for (int bid : order) {
        Block& b = f2.blocks[(size_t)bid];
        for (LirInstr& i : b.instrs) {
            if (i.op == LIR_GUARD_NUM || i.op == LIR_GUARD_TYPE || i.op == LIR_TRY_PUSH) {
                i.target = start[(size_t)i.target];
            }
        }
        if (b.hasTerm && isBranch(b.term.op)) b.term.target = start[(size_t)b.term.target];
    }
    std::vector<LirInstr> out;
    out.reserve((size_t)cursor);
    for (int bid : order) {
        const Block& b = f2.blocks[(size_t)bid];
        for (const LirInstr& i : b.instrs) out.push_back(i);
        if (b.hasTerm) out.push_back(b.term);
    }
    f->instrs = std::move(out);
    f->n_slots_v = f2.nSlotsV;
    f->n_slots_f = f2.nSlotsF;
    f->name_table = f2.nameTable;
}

}  // namespace qotc
