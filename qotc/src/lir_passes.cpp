// LIR 中端 pass（lir_opt.py 复刻）。第一批：内联（inline_calls_v2）。
#include "qotc/lir_passes.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "qotc/builtins.h"
#include "qotc/lir2.h"

namespace qotc {

bool isSpecialSlot(int32_t s) {
    return s >= 0 && ((uint32_t)s & LIR_UPVAL_BIT) != 0;
}

bool hasSpecialOps(const LirFunction& f) {
    std::vector<int32_t> uv;  // 复用缓冲：无分配 def/use 伴生
    for (const LirInstr& i : f.instrs) {
        if (i.op == LIR_THROW || i.op == LIR_TRY_PUSH || i.op == LIR_TRY_POP ||
            i.op == LIR_ENV_NEW || i.op == LIR_MAKE_CLOSURE || i.op == LIR_THROWVAL) {
            return true;
        }
        int32_t dv = 0;
        if (defVOf(i, &dv) && isSpecialSlot(dv)) return true;
        collectUseV(i, &uv);
        for (int32_t s : uv) {
            if (isSpecialSlot(s)) return true;
        }
    }
    return false;
}

// F64 组匹配（lir_opt._match_group 的逐条复刻）。结构体 GroupDesc 声明在
// lir_passes.h（供 pass_ssa.cpp 的组头保护复用同一真相源）。kind：0=arith 1=cmp 2=neg。
bool matchGroup(const std::vector<LirInstr>& ins, int k, GroupDesc* out) {
    const int n = (int)ins.size();
    auto head = [&](int j) {
        return j >= 0 && j < n && (ins[(size_t)j].op == LIR_LOAD_F64 ||
                                   ins[(size_t)j].op == LIR_MOV_F ||
                                   ins[(size_t)j].op == LIR_CONST_F64);
    };
    if (k + 3 < n && head(k) && head(k + 1) && ins[(size_t)k + 2].op >= LIR_ADD_F &&
        ins[(size_t)k + 2].op <= LIR_POW_F && ins[(size_t)k + 3].op == LIR_STORE_F64) {
        auto src = ins[(size_t)k + 3].srcOp;
        if (!src) src = ins[(size_t)k + 2].srcOp;
        if (!src || src->op != LIR_ARITH_GEN || !(src->pred >= 1 && src->pred <= 6)) {
            return false;
        }
        out->kind = 0;
        out->len = 4;
        out->heads = {k, k + 1};
        out->opIdx = k + 2;
        out->storeIdx = k + 3;
        out->src = src;
        return true;
    }
    if (k + 2 < n && head(k) && head(k + 1) && ins[(size_t)k + 2].op == LIR_CMP_F) {
        auto src = ins[(size_t)k + 2].srcOp;
        if (!src) return false;
        out->kind = 1;
        out->len = 3;
        out->heads = {k, k + 1};
        out->opIdx = k + 2;
        out->storeIdx = -1;
        out->src = src;
        return true;
    }
    if (k + 2 < n && head(k) && ins[(size_t)k + 1].op == LIR_NEG_F &&
        ins[(size_t)k + 2].op == LIR_STORE_F64) {
        auto src = ins[(size_t)k + 1].srcOp;
        if (!src) return false;
        out->kind = 2;
        out->len = 3;
        out->heads = {k};
        out->opIdx = k + 1;
        out->storeIdx = k + 2;
        out->src = src;
        return true;
    }
    return false;
}

namespace {

bool envFlag(const char* name, const char* want) {
    const char* v = std::getenv(name);
    return v != nullptr && std::strcmp(v, want) == 0;
}

// 把名字登记进 f2.name_table，返回下标。
int internName(Func2& f2, const std::string& name) {
    for (size_t k = 0; k < f2.nameTable.size(); k++) {
        if (f2.nameTable[k] == name) return (int)k;
    }
    f2.nameTable.push_back(name);
    return (int)f2.nameTable.size() - 1;
}

struct InlineScope {
    Func2* caller = nullptr;
    const Func2* callee = nullptr;
    std::map<int32_t, int32_t> vmap, fmap, nmap;
    int baseV = 0;
    int baseF = 0;
    std::vector<std::pair<int32_t, int32_t>> binds;

    InlineScope(Func2& call, const Func2& cal, const LirInstr* callIns) {
        caller = &call;
        callee = &cal;
        baseV = call.nSlotsV;
        baseF = call.nSlotsF;
        for (int s = 0; s < cal.nSlotsV; s++) vmap[s] = baseV + s;
        for (int s = 0; s < cal.nSlotsF; s++) fmap[s] = baseF + s;
        call.nSlotsV += cal.nSlotsV;
        call.nSlotsF += cal.nSlotsF;
        for (size_t idx = 0; idx < cal.nameTable.size(); idx++) {
            nmap[(int32_t)idx] = internName(call, cal.nameTable[idx]);
        }
        if (callIns) resolveParams(cal, *callIns);
    }

    void resolveParams(const Func2& cal, const LirInstr& call) {
        std::set<int32_t> written;
        bool hasCall = false;
        for (const Block& b : cal.blocks) {
            for (const LirInstr* ip : b.allInstrs()) {
                const SlotOps so = slotOps(*ip);
                for (int32_t s : so.defV) {
                    if (s >= 0) written.insert(s);
                }
                if (ip->op == LIR_CALL_USER || ip->op == LIR_CALL_BUILTIN ||
                    ip->op == LIR_CALL_MODULE || ip->op == LIR_CALL_DYNAMIC ||
                    ip->op == LIR_CALL_OMETHOD) {
                    hasCall = true;
                }
            }
        }
        const int nbind = std::min(call.argc, cal.nBindSlots);
        for (int p = 0; p < nbind && p < (int)call.args.size(); p++) {
            const int32_t arg = call.args[(size_t)p];
            const bool globalArg = arg >= 0 && ((uint32_t)arg & LIR_GLOBAL_BIT) != 0;
            if (!written.count((int32_t)p) && arg >= 0 && (!globalArg || !hasCall)) {
                vmap[(int32_t)p] = arg;
            } else {
                binds.emplace_back(vmap.count((int32_t)p) ? vmap.at((int32_t)p) : (int32_t)p,
                                   arg);
            }
        }
    }

    LirInstr apply(const LirInstr& ins) {
        LirInstr c = ins;
        renameInstr(c, vmap, fmap, &nmap);
        return c;
    }
};

bool inlineableV2(const Func2& callee, const std::unordered_set<std::string>& stack) {
    if (callee.kind != "user") return false;
    if (stack.count(callee.name)) return false;
    if (callee.instrCount() > kMaxInlineV2Instrs) return false;
    for (const Block& b : callee.blocks) {
        for (const LirInstr* ip : b.allInstrs()) {
            const LirInstr& i = *ip;
            if (i.op == LIR_REQUIRE || i.op == LIR_CALL_MODULE || i.op == LIR_CALL_DYNAMIC) {
                return false;
            }
            if (i.op == LIR_THROW || i.op == LIR_TRY_PUSH || i.op == LIR_TRY_POP ||
                i.op == LIR_ENV_NEW || i.op == LIR_MAKE_CLOSURE || i.op == LIR_THROWVAL) {
                return false;
            }
            if (isSpecialSlot(i.a)) return false;
            for (int32_t s : i.args) {
                if (isSpecialSlot(s)) return false;
            }
        }
    }
    return true;
}

void inlineOne(Func2& f2, int bid, int k, int32_t callDst, const Func2& callee,
               const std::unordered_set<std::string>& stack) {
    InlineScope scope(f2, callee, &f2.blocks[(size_t)bid].instrs[(size_t)k]);

    // ---- 拆块：pre(=blk) / callee 克隆 / merge ----
    std::vector<LirInstr> post(f2.blocks[(size_t)bid].instrs.begin() + k + 1,
                               f2.blocks[(size_t)bid].instrs.end());
    const int mergeId = f2.newBlock();
    f2.blocks[(size_t)mergeId].instrs = std::move(post);
    f2.blocks[(size_t)mergeId].hasTerm = f2.blocks[(size_t)bid].hasTerm;
    if (f2.blocks[(size_t)bid].hasTerm) {
        f2.blocks[(size_t)mergeId].term = f2.blocks[(size_t)bid].term;
    }
    f2.blocks[(size_t)mergeId].ft = f2.blocks[(size_t)bid].ft;
    f2.blocks[(size_t)bid].instrs.resize((size_t)k);
    f2.blocks[(size_t)bid].ft = -1;

    std::map<int, int> idmap;
    for (const Block& cb : callee.blocks) idmap[cb.id] = f2.newBlock();
    for (const Block& cb : callee.blocks) {
        Block& nb = f2.blocks[(size_t)idmap[cb.id]];
        nb.instrs.clear();
        for (const LirInstr& i : cb.instrs) nb.instrs.push_back(scope.apply(i));
        nb.hasTerm = cb.hasTerm;
        if (cb.hasTerm) nb.term = scope.apply(cb.term);
        nb.ft = cb.ft >= 0 ? idmap[cb.ft] : -1;
    }
    for (const Block& cb : callee.blocks) {
        Block& nb = f2.blocks[(size_t)idmap[cb.id]];
        if (nb.hasTerm && isBranch(nb.term.op)) nb.term.target = idmap[nb.term.target];
        for (LirInstr& i : nb.instrs) {
            if (i.op == LIR_GUARD_NUM) i.target = idmap[i.target];
        }
    }

    // ---- 形参绑定 ----
    for (const auto& bd : scope.binds) {
        LirInstr mv(LIR_MOV_V);
        mv.dst = bd.first;
        mv.a = bd.second;
        f2.blocks[(size_t)bid].instrs.push_back(mv);
    }
    f2.blocks[(size_t)bid].hasTerm = true;
    f2.blocks[(size_t)bid].term = LirInstr(LIR_JMP);
    f2.blocks[(size_t)bid].term.target = idmap[callee.entry];

    // ---- RET/STOP → 写回 call.dst + JMP merge ----
    for (const Block& cb : callee.blocks) {
        Block& nb = f2.blocks[(size_t)idmap[cb.id]];
        if (!nb.hasTerm) continue;
        if (nb.term.op == LIR_RET_V) {
            LirInstr mv(LIR_MOV_V);
            mv.dst = callDst;
            mv.a = nb.term.a;
            nb.instrs.push_back(mv);
            nb.term = LirInstr(LIR_JMP);
            nb.term.target = mergeId;
        } else if (nb.term.op == LIR_RET_F) {
            LirInstr st(LIR_STORE_F64);
            st.dst = callDst;
            st.a = nb.term.a;
            nb.instrs.push_back(st);
            nb.term = LirInstr(LIR_JMP);
            nb.term.target = mergeId;
        } else if (nb.term.op == LIR_STOP) {
            LirInstr cv(LIR_CONST_VAL);
            cv.dst = callDst;
            cv.a = -1;
            nb.instrs.push_back(cv);
            nb.term = LirInstr(LIR_JMP);
            nb.term.target = mergeId;
        }
    }

    // ---- 封锁展开链 ----
    std::unordered_set<std::string> blocked = stack;
    blocked.insert(callee.name);
    for (const Block& cb : callee.blocks) {
        Block& nb = f2.blocks[(size_t)idmap[cb.id]];
        for (LirInstr& i : nb.instrs) {
            if (i.op == LIR_CALL_USER && i.func_idx >= 0 &&
                i.func_idx < (int)f2.nameTable.size()) {
                if (blocked.count(f2.nameTable[(size_t)i.func_idx])) i.no_inline = true;
            }
        }
    }
    f2.rebuildCfg();
}

}  // namespace

// ---------------------------------------------------------------- N-01 提升

namespace {

// promote_globals 的操作数表（与 lir_opt._slots 逐项一致，含 CALL_OMETHOD 只收
// args、CMP_F 只收 dst 等"看似漏收"的细节 —— 差异就是静默错位）。
void promoteSlots(const LirInstr& i, std::vector<int32_t>* out) {
    const uint8_t op = i.op;
    auto add = [&](int32_t x) { out->push_back(x); };
    switch (op) {
        case LIR_CONST_VAL:
        case LIR_LOAD_F64:
        case LIR_STORE_F64:
        case LIR_MOV_V:
        case LIR_MOV_F:
        case LIR_BR_IF_NOT:
        case LIR_BR_IF:
        case LIR_BR_F:
        case LIR_RET_V:
        case LIR_UNARY_GEN:
        case LIR_CALL_DYNAMIC:
        case LIR_THROW:
        case LIR_THROWVAL:
        case LIR_ENV_NEW:
        case LIR_MAKE_CLOSURE:
            add(i.dst);
            add(i.a);
            break;
        case LIR_ARITH_GEN:
        case LIR_ADD_F:
        case LIR_SUB_F:
        case LIR_MUL_F:
        case LIR_DIV_F:
        case LIR_MOD_F:
        case LIR_POW_F:
            add(i.dst);
            add(i.a);
            add(i.b);
            break;
        case LIR_CMP_F: add(i.dst); break;
        case LIR_NEG_F:
            add(i.dst);
            add(i.a);
            break;
        case LIR_INDEX_GET:
            add(i.dst);
            add(i.a);
            add(i.b);
            break;
        case LIR_INDEX_SET:
            add(i.a);
            add(i.b);
            add(i.c);
            break;
        case LIR_FIELD_GET:
            add(i.dst);
            add(i.a);
            break;
        case LIR_FIELD_SET:
            add(i.a);
            add(i.c);
            break;
        case LIR_CALL_OMETHOD:
            for (int32_t s : i.args) add(s);
            break;
        case LIR_CALL_USER:
        case LIR_CALL_BUILTIN:
        case LIR_CALL_MODULE:
        case LIR_MAKE_ARRAY:
        case LIR_MAKE_DICT:
            for (int32_t s : i.args) add(s);
            break;
        default: break;
    }
}

}  // namespace

int promoteGlobals(LirProgram* prog) {
    if (envFlag("QOT_NO_PROMOTE", "1")) return 0;
    LirFunction* main = &prog->main;
    for (const LirFunction* f : prog->allFuncs()) {
        for (const LirInstr& i : f->instrs) {
            if (i.op == LIR_REQUIRE || i.op == LIR_CALL_MODULE || i.op == LIR_CALL_DYNAMIC) {
                return 0;
            }
        }
    }
    std::set<int32_t> mainGlobals;
    std::vector<int32_t> tmp;
    for (const LirInstr& i : main->instrs) {
        tmp.clear();
        promoteSlots(i, &tmp);
        for (int32_t s : tmp) {
            if (s >= 0 && ((uint32_t)s & LIR_GLOBAL_BIT)) {
                mainGlobals.insert(s & (int32_t)~LIR_GLOBAL_BIT);
            }
        }
    }
    if (mainGlobals.empty()) return 0;
    std::set<int32_t> others;
    for (const LirFunction* f : prog->allFuncs()) {
        if (f == main) continue;
        for (const LirInstr& i : f->instrs) {
            tmp.clear();
            promoteSlots(i, &tmp);
            for (int32_t s : tmp) {
                if (s >= 0 && ((uint32_t)s & LIR_GLOBAL_BIT)) {
                    others.insert(s & (int32_t)~LIR_GLOBAL_BIT);
                }
            }
        }
    }
    std::map<int32_t, int32_t> remap;  // 旧全局槽号（含 GLOBAL_BIT）→ 新局部槽号
    int32_t nxt = main->n_slots_v;
    for (int32_t g : mainGlobals) {
        if (others.count(g)) continue;
        remap[(int32_t)((uint32_t)g | LIR_GLOBAL_BIT)] = nxt;
        nxt++;
    }
    if (remap.empty()) return 0;
    main->n_slots_v = nxt;
    auto rw = [&](int32_t x) {
        auto it = remap.find(x);
        return it == remap.end() ? x : it->second;
    };
    for (LirInstr& i : main->instrs) {
        const uint8_t op = i.op;
        switch (op) {
            case LIR_CONST_VAL:
            case LIR_LOAD_F64:
            case LIR_STORE_F64:
            case LIR_MOV_V:
            case LIR_MOV_F:
            case LIR_BR_IF_NOT:
            case LIR_BR_IF:
            case LIR_BR_F:
            case LIR_RET_V:
            case LIR_UNARY_GEN:
            case LIR_CALL_DYNAMIC:
            case LIR_THROW:
            case LIR_THROWVAL:
            case LIR_ENV_NEW:
            case LIR_MAKE_CLOSURE:
                i.dst = rw(i.dst);
                i.a = rw(i.a);
                break;
            case LIR_ARITH_GEN:
            case LIR_ADD_F:
            case LIR_SUB_F:
            case LIR_MUL_F:
            case LIR_DIV_F:
            case LIR_MOD_F:
            case LIR_POW_F:
                i.dst = rw(i.dst);
                i.a = rw(i.a);
                i.b = rw(i.b);
                break;
            case LIR_CMP_F: i.dst = rw(i.dst); break;
            case LIR_NEG_F:
                i.dst = rw(i.dst);
                i.a = rw(i.a);
                break;
            case LIR_INDEX_GET:
                i.dst = rw(i.dst);
                i.a = rw(i.a);
                i.b = rw(i.b);
                break;
            case LIR_INDEX_SET:
                i.a = rw(i.a);
                i.b = rw(i.b);
                i.c = rw(i.c);
                break;
            case LIR_FIELD_GET:
                i.dst = rw(i.dst);
                i.a = rw(i.a);
                break;
            case LIR_FIELD_SET:
                i.a = rw(i.a);
                i.c = rw(i.c);
                break;
            case LIR_CALL_OMETHOD:
            case LIR_CALL_USER:
            case LIR_CALL_BUILTIN:
            case LIR_CALL_MODULE:
            case LIR_MAKE_ARRAY:
            case LIR_MAKE_DICT:
                for (int32_t& s : i.args) s = rw(s);
                break;
            default: break;
        }
    }
    return (int)remap.size();
}

// ---------------------------------------------------------------- T-44 F64

namespace {

// F64 槽键的整数编码（原 "l<fi>:<slot>"/"g<slot>"/"u<slot>" 字符串键的等价）。
// 热路径每指令每操作数一次键查询——字符串键在 240 模块上就是 800ms 的主要来源。
//   本地槽：(uint64)fi << 32 | uint32(slot)   （bit62-63 = 0）
//   全局槽：1<<62 | uint32(slot & ~GLOBAL_BIT)
//   upval ：2<<62 | uint32(slot)
using F64Key = uint64_t;
constexpr uint64_t F64K_GLOBAL = 1ull << 62;
constexpr uint64_t F64K_UPVAL = 2ull << 62;

F64Key f64KeyOf(int32_t slot, int fi) {
    if (slot >= 0 && ((uint32_t)slot & LIR_GLOBAL_BIT)) {
        return F64K_GLOBAL | (uint32_t)(slot & (int32_t)~LIR_GLOBAL_BIT);
    }
    if (slot >= 0 && ((uint32_t)slot & LIR_UPVAL_BIT)) return F64K_UPVAL | (uint32_t)slot;
    return ((uint64_t)(uint32_t)fi << 32) | (uint32_t)slot;
}

int f64KeyKind(F64Key k) {
    return (int)(k >> 62);  // 0 本地 / 1 全局 / 2 upval
}

// 【S3】QOT_NUM_LEGACY=1 关闭整数产生（与 lir_opt._num_legacy 同一判据：
// 环境变量非空且不等于 "0"）。
bool numLegacyMode() {
    static const bool on = [] {
        const char* e = std::getenv("QOT_NUM_LEGACY");
        if (e == nullptr) return false;
        const std::string s(e);
        return !s.empty() && s != "0";
    }();
    return on;
}

bool isNumConst(const std::vector<LirConstVal>& pool, int32_t idx) {
    if (idx < 0 || idx >= (int32_t)pool.size()) return false;
    const LirConstVal& v = pool[(size_t)idx];
    // 【S3】整数常量不得把槽拖进 F64 集（否则整数运算被特化成裸 double，
    // 结果变 VT_NUM 且 2^53 以上失精）。与 lir_opt.is_num_const 逐条同判据。
    if (v.kind == LirConstVal::Kind::Int && !numLegacyMode()) return false;
    return v.kind == LirConstVal::Kind::Int || v.kind == LirConstVal::Kind::Float;
}

// _rewrite_f64 的等价：返回改写指令数。
int rewriteF64(LirFunction* f, const std::unordered_set<F64Key>& f64, int fi) {
    std::vector<LirInstr> out;
    std::vector<int32_t> old2new;  // 逐下标映射（原 std::map 的等价，无节点分配）
    std::vector<std::pair<int, int>> reloc;  // (new_idx, old_target)
    bool hasStore = false;
    int32_t lsV = 0, lsF = 0;
    int n = 0;
    int32_t nextF = f->n_slots_f;

    auto allocF = [&]() { return nextF++; };
    auto vIsF64 = [&](int32_t slot) { return f64.count(f64KeyOf(slot, fi)) != 0; };

    const int total = (int)f->instrs.size();
    old2new.assign((size_t)total, 0);
    for (int oldPc = 0; oldPc < total; oldPc++) {
        const LirInstr ins = f->instrs[(size_t)oldPc];
        old2new[(size_t)oldPc] = (int)out.size();
        if (ins.op == LIR_JMP || ins.op == LIR_BR_IF_NOT || ins.op == LIR_BR_IF ||
            ins.op == LIR_BR_F) {
            LirInstr b(ins.op);
            b.a = ins.a;
            b.target = ins.target;
            out.push_back(b);
            reloc.emplace_back((int)out.size() - 1, ins.target);
            hasStore = false;
            continue;
        }
        if (ins.op == LIR_TRY_PUSH) {
            LirInstr t(LIR_TRY_PUSH);
            t.target = ins.target;
            out.push_back(t);
            reloc.emplace_back((int)out.size() - 1, ins.target);
            continue;
        }
        bool expanded = false;
        std::vector<LirInstr> seq;
        if (ins.op == LIR_ARITH_GEN && ins.pred >= 1 && ins.pred <= 6 && vIsF64(ins.a) &&
            vIsF64(ins.b)) {
            const int fa = allocF(), fb = allocF(), fd = allocF();
            LirInstr g1(LIR_LOAD_F64);
            g1.dst = fa;
            g1.a = ins.a;
            LirInstr g2(LIR_LOAD_F64);
            g2.dst = fb;
            g2.a = ins.b;
            LirInstr opf((uint8_t)(LIR_ADD_F + (ins.pred - 1)));
            opf.dst = fd;
            opf.a = fa;
            opf.b = fb;
            const auto srcRef = std::make_shared<LirInstr>(ins);
            opf.srcOp = srcRef;
            LirInstr st(LIR_STORE_F64);
            st.dst = ins.dst;
            st.a = fd;
            st.srcOp = srcRef;
            for (const LirInstr& g : {g1, g2}) {
                if (hasStore && lsV == g.a) {
                    LirInstr mf(LIR_MOV_F);
                    mf.dst = g.dst;
                    mf.a = lsF;
                    seq.push_back(mf);
                } else {
                    seq.push_back(g);
                }
                hasStore = false;
            }
            seq.push_back(opf);
            seq.push_back(st);
            expanded = true;
        } else if (ins.op == LIR_ARITH_GEN && ins.pred >= 7 && ins.pred <= 12 &&
                   vIsF64(ins.a) && vIsF64(ins.b)) {
            const int fa = allocF(), fb = allocF();
            LirInstr g1(LIR_LOAD_F64);
            g1.dst = fa;
            g1.a = ins.a;
            LirInstr g2(LIR_LOAD_F64);
            g2.dst = fb;
            g2.a = ins.b;
            for (const LirInstr& g : {g1, g2}) {
                if (hasStore && lsV == g.a) {
                    LirInstr mf(LIR_MOV_F);
                    mf.dst = g.dst;
                    mf.a = lsF;
                    seq.push_back(mf);
                } else {
                    seq.push_back(g);
                }
                hasStore = false;
            }
            LirInstr cp(LIR_CMP_F);
            cp.dst = ins.dst;
            cp.a = fa;
            cp.b = fb;
            cp.pred = ins.pred;
            cp.srcOp = std::make_shared<LirInstr>(ins);
            seq.push_back(cp);
            expanded = true;
        } else if (ins.op == LIR_UNARY_GEN && ins.pred == 1 && vIsF64(ins.a)) {
            const int fa = allocF(), fd = allocF();
            LirInstr g1(LIR_LOAD_F64);
            g1.dst = fa;
            g1.a = ins.a;
            if (hasStore && lsV == g1.a) {
                LirInstr mf(LIR_MOV_F);
                mf.dst = fa;
                mf.a = lsF;
                seq.push_back(mf);
            } else {
                seq.push_back(g1);
            }
            LirInstr ng(LIR_NEG_F);
            ng.dst = fd;
            ng.a = fa;
            ng.srcOp = std::make_shared<LirInstr>(ins);
            LirInstr st(LIR_STORE_F64);
            st.dst = ins.dst;
            st.a = fd;
            seq.push_back(ng);
            seq.push_back(st);
            expanded = true;
        }
        if (!expanded) {
            out.push_back(ins);
            hasStore = false;
        } else {
            out.insert(out.end(), seq.begin(), seq.end());
            const LirInstr& tail = seq.back();
            if (tail.op == LIR_STORE_F64) {
                hasStore = true;
                lsV = tail.dst;
                lsF = tail.a;
            } else {
                hasStore = false;
            }
            n++;
        }
    }
    for (const auto& r : reloc) {
        if (r.second < 0 || r.second >= total) {
            cfgFail("F64 改写：跳转旧目标 " + std::to_string(r.second) + " 不存在");
        }
        out[(size_t)r.first].target = old2new[(size_t)r.second];
    }
    f->instrs = std::move(out);
    f->n_slots_f = nextF;
    return n;
}

}  // namespace

int inferF64(LirProgram* prog) {
    std::vector<LirFunction*> funcs = prog->allFuncsMut();
    std::unordered_map<std::string, int> nameToFn;
    {
        int k = 0;
        for (auto& kv : prog->funcs) {
            if (!kv.second.name.empty()) nameToFn[kv.second.name] = k + 1;
            k++;
        }
    }
    // nameToFn 的值 = all_funcs 下标（main 占 0，funcs 从 1 开始按 key 升序）
    constexpr uint8_t W_NUM = 1, W_FLOW = 2, W_OTHER = 4;
    std::unordered_map<F64Key, uint8_t> writers;  // 键 → 写形态位集（原 set<string>）
    auto wk = [&](F64Key k, uint8_t bit) { writers[k] |= bit; };
    struct CallEdge {
        F64Key ck, sk;
    };
    std::vector<CallEdge> callEdges;
    std::vector<std::pair<F64Key, F64Key>> movEdges;
    std::vector<std::pair<F64Key, std::vector<F64Key>>> arithDeps;

    for (int fi = 0; fi < (int)funcs.size(); fi++) {
        LirFunction* f = funcs[(size_t)fi];
        for (const LirInstr& i : f->instrs) {
            if (i.op == LIR_BR_IF_NOT || i.op == LIR_BR_IF || i.op == LIR_JMP ||
                i.op == LIR_RET_V || i.op == LIR_STOP || i.op == LIR_NOP ||
                i.op == LIR_RET_F || i.op == LIR_MOV_F) {
                continue;
            }
            if (i.op == LIR_CONST_VAL) {
                wk(f64KeyOf(i.dst, fi),
                   isNumConst(prog->const_pool, i.a) ? W_NUM : W_OTHER);
            } else if (i.op == LIR_ARITH_GEN && i.pred >= 1 && i.pred <= 6) {
                wk(f64KeyOf(i.dst, fi), W_NUM);
                arithDeps.push_back({f64KeyOf(i.dst, fi),
                                     {f64KeyOf(i.a, fi), f64KeyOf(i.b, fi)}});
            } else if (i.op == LIR_UNARY_GEN && i.pred == 1) {
                wk(f64KeyOf(i.dst, fi), W_NUM);
                arithDeps.push_back({f64KeyOf(i.dst, fi), {f64KeyOf(i.a, fi)}});
            } else if (i.op == LIR_STORE_F64) {
                wk(f64KeyOf(i.dst, fi), W_NUM);
            } else if (i.op == LIR_MOV_V) {
                const F64Key dk = f64KeyOf(i.dst, fi);
                wk(dk, W_FLOW);
                movEdges.emplace_back(dk, f64KeyOf(i.a, fi));
            } else if (i.op == LIR_CALL_BUILTIN) {
                const std::string* nm = nullptr;
                if (i.func_idx >= 0 && i.func_idx < (int)f->name_table.size()) {
                    nm = &f->name_table[(size_t)i.func_idx];
                }
                wk(f64KeyOf(i.dst, fi),
                   (nm && numericBuiltinNames().count(*nm)) ? W_NUM : W_OTHER);
            } else if (i.op == LIR_CALL_MODULE || i.op == LIR_CALL_DYNAMIC ||
                       i.op == LIR_INDEX_GET || i.op == LIR_MAKE_ARRAY ||
                       i.op == LIR_MAKE_DICT || i.op == LIR_REQUIRE ||
                       i.op == LIR_LOAD_F64 || i.op == LIR_CMP_F) {
                if (i.op != LIR_LOAD_F64 && i.op != LIR_CMP_F) {
                    wk(f64KeyOf(i.dst, fi), W_OTHER);
                }
            } else if (i.op == LIR_FIELD_GET || i.op == LIR_CALL_OMETHOD) {
                wk(f64KeyOf(i.dst, fi), W_OTHER);
            }
            if (i.op == LIR_CALL_USER) {
                wk(f64KeyOf(i.dst, fi), W_OTHER);
                if (i.func_idx >= 0 && i.func_idx < (int)f->name_table.size()) {
                    auto it = nameToFn.find(f->name_table[(size_t)i.func_idx]);
                    if (it != nameToFn.end()) {
                        const int ci = it->second;
                        const LirFunction* callee = funcs[(size_t)ci];
                        for (int pos = 0; pos < (int)i.args.size(); pos++) {
                            if (pos < callee->n_bind_slots) {
                                callEdges.push_back(
                                    {f64KeyOf(pos, ci), f64KeyOf(i.args[(size_t)pos], fi)});
                            }
                        }
                    }
                }
            }
            if (i.op == LIR_CMP_F || (i.op == LIR_ARITH_GEN && i.pred >= 7) ||
                (i.op == LIR_UNARY_GEN && i.pred == 2)) {
                wk(f64KeyOf(i.dst, fi), W_OTHER);
            }
        }
    }

    std::unordered_set<F64Key> f64;
    for (const auto& kv : writers) {
        if (f64KeyKind(kv.first) == 2) continue;  // upval 槽不参与（原 'u' 前缀过滤）
        if (kv.second != 0 && (kv.second & ~uint8_t(W_NUM | W_FLOW)) == 0) {
            f64.insert(kv.first);
        }
    }
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& e : movEdges) {
            if (!f64.count(e.second) && f64.count(e.first)) {
                f64.erase(e.first);
                changed = true;
            }
        }
        for (const auto& e : arithDeps) {
            if (!f64.count(e.first)) continue;
            for (F64Key s : e.second) {
                if (!f64.count(s)) {
                    f64.erase(e.first);
                    changed = true;
                    break;
                }
            }
        }
        for (const auto& e : callEdges) {
            if (!f64.count(e.sk) && f64.count(e.ck)) {
                f64.erase(e.ck);
                changed = true;
            }
        }
    }

    int count = 0;
    for (int fi = 0; fi < (int)funcs.size(); fi++) {
        count += rewriteF64(funcs[(size_t)fi], f64, fi);
        funcs[(size_t)fi]->f64_slots.clear();
    }
    // f64_slots 单遍回填（原实现每函数扫全集合比前缀 → O(F×|f64|) 字符串比较）。
    for (F64Key k : f64) {
        if (f64KeyKind(k) != 0) continue;
        const int fi = (int)((k >> 32) & 0x3FFFFFFFull);
        if (fi < 0 || fi >= (int)funcs.size()) continue;
        funcs[(size_t)fi]->f64_slots.insert((int)(int32_t)(uint32_t)k);
    }
    return count;
}

// ---------------------------------------------------------------- 窥孔四连

namespace {

std::vector<int> leadersOf(const LirFunction& f) {
    const int n = (int)f.instrs.size();
    std::set<int> ld;
    ld.insert(0);
    for (int pc = 0; pc < n; pc++) {
        const LirInstr& i = f.instrs[(size_t)pc];
        if (isBranch(i.op)) {
            if (i.target >= 0 && i.target < n) ld.insert(i.target);
            if (pc + 1 < n) ld.insert(pc + 1);
        } else if (i.op == LIR_GUARD_NUM || i.op == LIR_TRY_PUSH) {
            if (i.target >= 0 && i.target < n) ld.insert(i.target);
        } else if (i.op == LIR_RET_V || i.op == LIR_RET_F || i.op == LIR_STOP ||
                   i.op == LIR_THROW) {
            if (pc + 1 < n) ld.insert(pc + 1);
        }
    }
    std::vector<int> out;
    for (int x : ld) {
        if (x >= 0 && x < n) out.push_back(x);
    }
    return out;
}

int ldGt(const std::vector<int>& ld, int pc, int n) {
    int k = (int)(std::upper_bound(ld.begin(), ld.end(), pc) - ld.begin());
    return k < (int)ld.size() ? ld[(size_t)k] : n;
}

void compactInstrs(LirFunction* f, const std::set<int>& drop) {
    if (drop.empty()) return;
    const int n = (int)f->instrs.size();
    std::vector<int> old2new((size_t)n, 0);
    int kept = 0;
    for (int k = 0; k < n; k++) {
        if (drop.count(k)) continue;
        old2new[(size_t)k] = kept++;
    }
    // 被删指令映射到右侧第一个存活指令（尾部则映射到末尾）。
    int pending = kept;
    for (int k = n - 1; k >= 0; k--) {
        if (drop.count(k)) {
            old2new[(size_t)k] = pending;
        } else {
            pending = old2new[(size_t)k];
        }
    }
    std::vector<LirInstr> out;
    out.reserve((size_t)kept);
    for (int k = 0; k < n; k++) {
        if (!drop.count(k)) out.push_back(f->instrs[(size_t)k]);
    }
    for (LirInstr& i : out) {
        if (i.op == LIR_JMP || i.op == LIR_BR_IF_NOT || i.op == LIR_BR_IF ||
            i.op == LIR_BR_F || i.op == LIR_GUARD_NUM || i.op == LIR_TRY_PUSH) {
            if (i.target >= 0 && i.target < n) i.target = old2new[(size_t)i.target];
        }
    }
    f->instrs = std::move(out);
}

bool isPureOp(uint8_t op) {
    switch (op) {
        case LIR_CONST_VAL:
        case LIR_CONST_F64:
        case LIR_MOV_V:
        case LIR_MOV_F:
        case LIR_LOAD_F64:
        case LIR_STORE_F64:
        case LIR_ADD_F:
        case LIR_SUB_F:
        case LIR_MUL_F:
        case LIR_DIV_F:
        case LIR_MOD_F:
        case LIR_POW_F:
        case LIR_CMP_F:
        case LIR_NEG_F: return true;
        default: return false;
    }
}

bool poolNum(const std::vector<LirConstVal>& pool, int32_t idx, double* out) {
    if (idx < 0 || idx >= (int32_t)pool.size()) return false;
    const LirConstVal& v = pool[(size_t)idx];
    if (v.kind == LirConstVal::Kind::Int) {
        *out = (double)v.i;
        return true;
    }
    if (v.kind == LirConstVal::Kind::Float) {
        *out = v.f;
        return true;
    }
    return false;
}

}  // namespace

// 块内前向状态版（原“逐 LOAD 反向扫描”的等价改写）：
// 块内每槽的最近一次 def 只需扫一遍；全局槽另记块内最近一次调用位置。
int foldConstLoads(LirProgram* prog) {
    int cnt = 0;
    struct LastDef {
        int32_t pc = -1;
        int32_t poolIdx = -1;
        uint8_t op = 0;
    };
    std::vector<LastDef> last;   // 局部 v 槽（stamp 版本化，块边界免清零）
    std::vector<int32_t> stamp;
    std::unordered_map<int32_t, LastDef> gLast;  // 全局槽（稀疏）
    for (LirFunction* f : prog->allFuncsMut()) {
        if (hasSpecialOps(*f)) continue;
        const std::vector<int> ld = leadersOf(*f);
        if (ld.empty()) continue;
        const int n = (int)f->instrs.size();
        const int nslots = std::max<int32_t>(f->n_slots_v, 1);
        last.assign((size_t)nslots, LastDef{});
        stamp.assign((size_t)nslots, -1);
        gLast.clear();
        int blockVer = 0;
        for (size_t bi = 0; bi < ld.size(); bi++) {
            const int bstart = ld[bi];
            const int bend = (bi + 1 < ld.size()) ? ld[bi + 1] : n;
            blockVer++;
            int lastCallPc = -1;
            for (int pc = bstart; pc < bend; pc++) {
                LirInstr& i = f->instrs[(size_t)pc];
                if (i.op == LIR_LOAD_F64 && i.a >= 0) {
                    const int32_t s = i.a;
                    const bool isG = ((uint32_t)s & LIR_GLOBAL_BIT) != 0;
                    LastDef hit;
                    bool have = false;
                    if (isG) {
                        auto it = gLast.find(s);
                        if (it != gLast.end()) {
                            hit = it->second;
                            have = true;
                        }
                    } else if (s < nslots && stamp[(size_t)s] == blockVer) {
                        hit = last[(size_t)s];
                        have = true;
                    }
                    double v = 0.0;
                    if (have && hit.op == LIR_CONST_VAL &&
                        poolNum(prog->const_pool, hit.poolIdx, &v)) {
                        // 全局槽：CONST_VAL 与 LOAD 之间不得有调用
                        //（被调方可能改写同名全局）。
                        if (!(isG && lastCallPc > hit.pc)) {
                            i.op = LIR_CONST_F64;
                            i.imm = v;
                            i.a = -1;
                            cnt++;
                        }
                    }
                }
                const uint8_t op = i.op;
                if (op == LIR_CALL_USER || op == LIR_CALL_BUILTIN || op == LIR_CALL_MODULE ||
                    op == LIR_CALL_DYNAMIC || op == LIR_REQUIRE) {
                    lastCallPc = pc;
                }
                int32_t d = 0;
                if (defVOf(i, &d) && d >= 0) {
                    LastDef rec;
                    rec.pc = pc;
                    rec.op = op;
                    rec.poolIdx = (op == LIR_CONST_VAL) ? i.a : -1;
                    if (((uint32_t)d & LIR_GLOBAL_BIT) != 0) {
                        gLast[d] = rec;
                    } else if (d < nslots) {
                        stamp[(size_t)d] = blockVer;
                        last[(size_t)d] = rec;
                    }
                }
            }
        }
    }
    return cnt;
}

int forwardStores(LirProgram* prog) {
    int cnt = 0;
    std::vector<int32_t> uv;
    for (LirFunction* f : prog->allFuncsMut()) {
        if (hasSpecialOps(*f)) continue;
        const std::vector<int> ldv = leadersOf(*f);
        const std::set<int> ldset(ldv.begin(), ldv.end());
        const int n = (int)f->instrs.size();
        const int nslots = std::max<int32_t>(f->n_slots_v, 1);
        // 只需局部 v 槽的读次数（候选 t 恒为局部槽；全局读计数不参与查询）。
        std::vector<int32_t> uses((size_t)nslots, 0);
        for (const LirInstr& i : f->instrs) {
            collectUseV(i, &uv);
            for (int32_t s : uv) {
                if (s >= 0 && !((uint32_t)s & LIR_GLOBAL_BIT) && s < nslots) uses[(size_t)s]++;
            }
        }
        std::set<int> drop;
        for (int pc = 0; pc + 1 < n; pc++) {
            LirInstr& a = f->instrs[(size_t)pc];
            const LirInstr& b = f->instrs[(size_t)pc + 1];
            if (a.op != LIR_STORE_F64 || b.op != LIR_MOV_V || b.a != a.dst) continue;
            if (ldset.count(pc + 1)) continue;
            const int32_t t = a.dst;
            if (t < 0 || ((uint32_t)t & LIR_GLOBAL_BIT) || t >= nslots) continue;
            if (uses[(size_t)t] != 1) continue;
            std::shared_ptr<LirInstr> src = a.srcOp;
            if (!src && pc >= 1) {
                const uint8_t pop = f->instrs[(size_t)pc - 1].op;
                if (pop >= LIR_ADD_F && pop <= LIR_POW_F) {
                    src = f->instrs[(size_t)pc - 1].srcOp;
                }
            }
            if (!src) continue;
            a.dst = b.dst;
            src->dst = b.dst;
            drop.insert(pc + 1);
            cnt++;
        }
        compactInstrs(f, drop);
    }
    return cnt;
}

int propagateCopies(LirProgram* prog) {
    int cnt = 0;
    std::vector<int32_t> uv;
    std::vector<std::vector<int>> usePos, defPos;
    for (LirFunction* f : prog->allFuncsMut()) {
        if (hasSpecialOps(*f)) continue;
        const std::vector<int> ld = leadersOf(*f);
        const int n = (int)f->instrs.size();
        const int nslots = std::max<int32_t>(f->n_slots_v, 1);
        std::vector<int32_t> uses((size_t)nslots, 0), ndefs((size_t)nslots, 0);
        usePos.assign((size_t)nslots, {});
        defPos.assign((size_t)nslots, {});
        for (int pc = 0; pc < n; pc++) {
            const LirInstr& i = f->instrs[(size_t)pc];
            collectUseV(i, &uv);
            for (size_t k = 0; k < uv.size(); k++) {
                const int32_t s = uv[k];
                if (s < 0) continue;
                if (((uint32_t)s & LIR_GLOBAL_BIT) || s >= nslots) continue;
                uses[(size_t)s]++;  // 出现次数（need/total 的比对口径）
                bool first = true;  // 同指令内重复槽只记一次位置（hits 是「指令表」）
                for (size_t q = 0; q < k; q++) {
                    if (uv[q] == s) {
                        first = false;
                        break;
                    }
                }
                if (first) usePos[(size_t)s].push_back(pc);
            }
            int32_t d = 0;
            if (defVOf(i, &d) && d >= 0 && !((uint32_t)d & LIR_GLOBAL_BIT) && d < nslots) {
                ndefs[(size_t)d]++;
                defPos[(size_t)d].push_back(pc);
            }
        }
        std::set<int> drop;
        std::vector<int> hits;
        for (int pc = 0; pc < n; pc++) {
            if (f->instrs[(size_t)pc].op != LIR_MOV_V) continue;
            const int32_t x = f->instrs[(size_t)pc].dst;
            const int32_t y = f->instrs[(size_t)pc].a;
            if (x < 0 || y < 0 || x == y) continue;
            if (((uint32_t)x & LIR_GLOBAL_BIT) || ((uint32_t)y & LIR_GLOBAL_BIT)) continue;
            if (x >= nslots || y >= nslots) continue;
            if (ndefs[(size_t)x] != 1) continue;
            const int end = ldGt(ld, pc, n);
            // 扫描上界 = min(块尾, y 的第一次重定义)：原实现在 y 重定义处 break。
            int limit = end;
            const std::vector<int>& dy = defPos[(size_t)y];
            auto dit = std::upper_bound(dy.begin(), dy.end(), pc);
            if (dit != dy.end() && *dit < limit) limit = *dit;
            const std::vector<int>& dx = usePos[(size_t)x];
            const auto uit = std::upper_bound(dx.begin(), dx.end(), pc);
            hits.clear();
            for (auto it = uit; it != dx.end() && *it < limit; ++it) hits.push_back(*it);
            int need = 0;
            for (int k : hits) {
                collectUseV(f->instrs[(size_t)k], &uv);
                for (int32_t s : uv) {
                    if (s == x) need++;
                }
            }
            const int total = uses[(size_t)x];
            if (need != total) continue;
            int doneCount = 0;
            for (int k : hits) doneCount += replaceVuse(f->instrs[(size_t)k], x, y);
            if (doneCount != need) {
                cfgFail("propagate_copies: 操作数改写数不一致 " + std::to_string(doneCount) +
                        " != " + std::to_string(need));
            }
            drop.insert(pc);
            cnt++;
        }
        compactInstrs(f, drop);
    }
    return cnt;
}

int eliminateDeadSlots(LirProgram* prog) {
    int cnt = 0;
    std::vector<int32_t> uv, uf;
    std::vector<int32_t> usesV, usesF;  // 排序去重后的成员表（二分查询）
    for (LirFunction* f : prog->allFuncsMut()) {
        if (hasSpecialOps(*f)) continue;
        for (;;) {
            usesV.clear();
            usesF.clear();
            for (const LirInstr& i : f->instrs) {
                collectUseV(i, &uv);
                for (int32_t s : uv) {
                    if (s >= 0) usesV.push_back(s);
                }
                collectUseF(i, &uf);
                for (int32_t s : uf) {
                    if (s >= 0) usesF.push_back(s);
                }
            }
            std::sort(usesV.begin(), usesV.end());
            usesV.erase(std::unique(usesV.begin(), usesV.end()), usesV.end());
            std::sort(usesF.begin(), usesF.end());
            usesF.erase(std::unique(usesF.begin(), usesF.end()), usesF.end());
            int removed = 0;
            std::set<int> drop;
            for (int idx = 0; idx < (int)f->instrs.size(); idx++) {
                const LirInstr& i = f->instrs[(size_t)idx];
                if (!isPureOp(i.op)) continue;
                int32_t dv = 0, df = 0;
                const bool hasV = defVOf(i, &dv);
                const bool hasF = defFOf(i, &df);
                if (!hasV && !hasF) continue;
                bool dead = true;
                if (hasV) {
                    if (dv < 0 || ((uint32_t)dv & LIR_GLOBAL_BIT) ||
                        std::binary_search(usesV.begin(), usesV.end(), dv)) {
                        dead = false;
                    }
                }
                if (dead && hasF) {
                    if (std::binary_search(usesF.begin(), usesF.end(), df)) dead = false;
                }
                if (dead) {
                    removed++;
                    drop.insert(idx);
                }
            }
            if (!removed) break;
            compactInstrs(f, drop);
            cnt += removed;
        }
    }
    return cnt;
}

int peepholeStage(LirProgram* prog) {
    const bool peeph = !envFlag("QOT_NO_PEEPH", "1");
    int n = 0;
    if (peeph && !envFlag("QOT_NO_FOLD", "1")) n += foldConstLoads(prog);
    if (peeph && !envFlag("QOT_NO_FWD", "1")) n += forwardStores(prog);
    if (peeph && !envFlag("QOT_NO_COPY", "1")) n += propagateCopies(prog);
    if (peeph && !envFlag("QOT_NO_DEAD", "1")) n += eliminateDeadSlots(prog);
    return n;
}

// ---------------------------------------------------------------- N-02 去装箱

namespace {

constexpr int kMaxUnboxInstrs = 400;
constexpr int kMaxUnboxSlots = 24;

// 槽的写入形态不动点类型证明（PROMAX-G4）。返回 VT tag，或 -1。
int slotStaticType(const std::vector<LirInstr>& instrs, int32_t slot,
                   const std::vector<LirConstVal>& pool) {
    constexpr int kUnk = 0, kPoison = -1;
    std::map<int32_t, int> tags;
    auto get = [&](int32_t s) {
        auto it = tags.find(s);
        return it == tags.end() ? kUnk : it->second;
    };
    bool changed = true;
    int rounds = 0;
    while (changed && rounds < 8) {
        changed = false;
        rounds++;
        for (const LirInstr& i : instrs) {
            const SlotOps so = slotOps(i);
            for (int32_t ds : so.defV) {
                if (ds < 0 || isSpecialSlot(ds)) continue;
                const int cur = get(ds);
                if (cur == kPoison) continue;
                int t = -2;  // -2 = 未定
                if (i.op == LIR_MAKE_ARRAY) {
                    t = 5;
                } else if (i.op == LIR_MAKE_DICT) {
                    t = 6;
                } else if (i.op == LIR_CONST_VAL && i.a >= 0 &&
                           i.a < (int32_t)pool.size() &&
                           pool[(size_t)i.a].kind == LirConstVal::Kind::Str) {
                    t = 4;
                } else if (i.op == LIR_ARITH_GEN && i.pred == 1 && i.a >= 0) {
                    t = get(i.a);
                    if (t == kUnk) continue;
                } else if (i.op == LIR_MOV_V && i.a >= 0) {
                    t = get(i.a);
                    if (t == kUnk) continue;
                } else {
                    if (cur != kPoison) {
                        tags[ds] = kPoison;
                        changed = true;
                    }
                    continue;
                }
                if (t == -2 || t == kUnk || t == kPoison) {
                    tags[ds] = kPoison;
                    changed = true;
                    continue;
                }
                if (cur == kUnk) {
                    tags[ds] = t;
                    changed = true;
                } else if (cur != t) {
                    tags[ds] = kPoison;
                    changed = true;
                }
            }
        }
    }
    auto it = tags.find(slot);
    if (it == tags.end()) return -1;
    return it->second > 0 ? it->second : -1;
}

bool tryUnboxLoop(Func2& f2, const Loop& lp, const std::vector<LirConstVal>& pool) {
    const std::set<int>& body = lp.body;
    int ninstr = 0;
    for (int b : body) ninstr += (int)f2.blocks[(size_t)b].instrs.size() + 1;
    if (ninstr > kMaxUnboxInstrs) return false;
    for (int p : f2.blocks[(size_t)lp.header].preds) {
        for (const LirInstr& i : f2.blocks[(size_t)p].instrs) {
            if ((i.op == LIR_GUARD_NUM || i.op == LIR_GUARD_TYPE) && i.target == lp.header) {
                return false;
            }
        }
    }

    std::vector<std::pair<int, int>> groupAt;  // (bid, k)
    std::vector<GroupDesc> groups;
    for (int bid : body) {
        const std::vector<LirInstr>& ins = f2.blocks[(size_t)bid].instrs;
        int k = 0;
        while (k < (int)ins.size()) {
            GroupDesc g;
            if (!matchGroup(ins, k, &g)) {
                k++;
            } else {
                groupAt.emplace_back(bid, k);
                groups.push_back(g);
                k += g.len;
            }
        }
    }

    std::map<int32_t, int> tguard;
    if (!envFlag("QOT_NO_TGUARD", "1")) {
        std::set<int32_t> bodyDefs;
        bool bodyCalls = false;
        for (int bid : body) {
            const Block& blk = f2.blocks[(size_t)bid];
            for (const LirInstr& bi : blk.instrs) {
                for (int32_t ds : slotOps(bi).defV) {
                    if (ds >= 0) bodyDefs.insert(ds);
                }
                if (bi.op == LIR_CALL_USER || bi.op == LIR_CALL_BUILTIN ||
                    bi.op == LIR_CALL_MODULE || bi.op == LIR_CALL_DYNAMIC ||
                    bi.op == LIR_REQUIRE) {
                    bodyCalls = true;
                }
            }
            if (blk.hasTerm) {
                const uint8_t op = blk.term.op;
                if (op == LIR_CALL_USER || op == LIR_CALL_BUILTIN || op == LIR_CALL_MODULE ||
                    op == LIR_CALL_DYNAMIC || op == LIR_REQUIRE) {
                    bodyCalls = true;
                }
            }
        }
        std::vector<LirInstr> allInstrs;
        for (const Block& b : f2.blocks) {
            for (const LirInstr& i : b.instrs) allInstrs.push_back(i);
        }
        for (int bid : body) {
            for (const LirInstr& bi : f2.blocks[(size_t)bid].instrs) {
                if (bi.op != LIR_INDEX_GET && bi.op != LIR_INDEX_SET) continue;
                const int32_t cslot = bi.a;
                if (tguard.count(cslot) || cslot < 0 || isSpecialSlot(cslot) ||
                    bodyDefs.count(cslot)) {
                    continue;
                }
                if (isGlobalSlot(cslot) && bodyCalls) continue;
                const int tag = slotStaticType(allInstrs, cslot, pool);
                if (tag > 0) tguard[cslot] = tag;
            }
        }
    }
    if (groups.empty() && tguard.empty()) return false;

    if (tguard.empty()) {
        for (int bid : body) {
            for (const LirInstr& i : f2.blocks[(size_t)bid].instrs) {
                if (i.op == LIR_REQUIRE || i.op == LIR_CALL_MODULE ||
                    i.op == LIR_CALL_DYNAMIC) {
                    return false;
                }
            }
        }
    }

    std::map<int32_t, std::vector<const LirInstr*>> defsIn;
    std::map<int32_t, std::vector<std::pair<int, int>>> usesIn;
    for (int bid : body) {
        const Block& blk = f2.blocks[(size_t)bid];
        for (int idx = 0; idx < (int)blk.instrs.size(); idx++) {
            const LirInstr& i = blk.instrs[(size_t)idx];
            const SlotOps so = slotOps(i);
            for (int32_t s : so.defV) {
                if (s >= 0) defsIn[s].push_back(&i);
            }
            for (int32_t s : so.useV) {
                if (s >= 0) usesIn[s].emplace_back(bid, idx);
            }
        }
        if (blk.hasTerm) {
            for (int32_t s : slotOps(blk.term).useV) {
                if (s >= 0) usesIn[s].emplace_back(bid, -1);
            }
        }
    }

    std::set<int32_t> groupDefs, groupReads;
    for (size_t gi = 0; gi < groups.size(); gi++) {
        const GroupDesc& g = groups[gi];
        const std::vector<LirInstr>& ins = f2.blocks[(size_t)groupAt[gi].first].instrs;
        if (g.storeIdx >= 0) groupDefs.insert(ins[(size_t)g.storeIdx].dst);
        for (int h : g.heads) {
            if (ins[(size_t)h].op == LIR_LOAD_F64 && ins[(size_t)h].a >= 0) {
                groupReads.insert(ins[(size_t)h].a);
            }
        }
    }

    std::set<int32_t> cand = groupDefs;
    cand.insert(groupReads.begin(), groupReads.end());

    auto gVinputs = [&](size_t gi) {
        std::vector<int32_t> out;
        const std::vector<LirInstr>& ins = f2.blocks[(size_t)groupAt[gi].first].instrs;
        for (int h : groups[gi].heads) {
            if (ins[(size_t)h].op == LIR_LOAD_F64) out.push_back(ins[(size_t)h].a);
        }
        return out;
    };

    std::map<std::pair<int, int>, int32_t> headSlot;
    for (size_t gi = 0; gi < groups.size(); gi++) {
        const std::vector<LirInstr>& ins = f2.blocks[(size_t)groupAt[gi].first].instrs;
        for (int h : groups[gi].heads) {
            if (ins[(size_t)h].op == LIR_LOAD_F64) {
                headSlot[{groupAt[gi].first, h}] = ins[(size_t)h].a;
            }
        }
    }

    for (;;) {
        std::set<int32_t> dropped;
        for (int32_t s : cand) {
            if (isGlobalSlot(s)) {
                dropped.insert(s);
                continue;
            }
            auto dit = defsIn.find(s);
            if (dit != defsIn.end()) {
                for (const LirInstr* ip : dit->second) {
                    if (!groupDefs.count(s) || ip->op != LIR_STORE_F64) {
                        dropped.insert(s);
                        break;
                    }
                }
            }
            if (dropped.count(s)) continue;
            auto uit = usesIn.find(s);
            if (uit != usesIn.end()) {
                for (const auto& u : uit->second) {
                    auto hs = headSlot.find(u);
                    if (hs != headSlot.end() && hs->second == s) continue;
                    dropped.insert(s);
                    break;
                }
            }
        }
        for (int32_t s : dropped) cand.erase(s);
        dropped.clear();
        for (size_t gi = 0; gi < groups.size(); gi++) {
            const std::vector<int32_t> vin = gVinputs(gi);
            bool allIn = true;
            for (int32_t x : vin) {
                if (!cand.count(x)) {
                    allIn = false;
                    break;
                }
            }
            if (allIn) continue;
            for (int32_t x : vin) {
                if (cand.count(x) && defsIn.count(x)) dropped.insert(x);
            }
            if (groups[gi].storeIdx >= 0) {
                const int32_t dst =
                    f2.blocks[(size_t)groupAt[gi].first].instrs[(size_t)groups[gi].storeIdx].dst;
                if (cand.count(dst) && defsIn.count(dst)) dropped.insert(dst);
            }
        }
        for (int32_t s : dropped) cand.erase(s);
        if (dropped.empty()) break;
    }

    if (std::getenv("QOT_DBG_UNBOX")) {
        std::string cs;
        for (int32_t s : cand) cs += std::to_string(s) + ",";
        std::fprintf(stderr, "[unbox] header=%d groups=%d cand=[%s] tguard=%d\n", lp.header,
                     (int)groups.size(), cs.c_str(), (int)tguard.size());
    }
    if (cand.empty()) {
        if (tguard.empty()) return false;
    }
    if ((int)cand.size() > kMaxUnboxSlots) {
        if (tguard.empty()) return false;
    }
    std::vector<int32_t> variant;
    for (int32_t s : cand) {
        if (defsIn.count(s)) variant.push_back(s);
    }
    if (variant.empty() && tguard.empty()) return false;
    if (!groups.empty() && tguard.empty()) {
        bool anyFull = false;
        for (size_t gi = 0; gi < groups.size(); gi++) {
            bool allIn = true;
            for (int32_t x : gVinputs(gi)) {
                if (!cand.count(x)) {
                    allIn = false;
                    break;
                }
            }
            if (allIn) {
                anyFull = true;
                break;
            }
        }
        if (!anyFull) return false;
    }

    std::map<int32_t, int32_t> mirrors;
    int32_t nxt = f2.nSlotsF;
    for (int32_t s : cand) mirrors[s] = nxt++;
    f2.nSlotsF = nxt;

    std::map<int, int> idmap;
    for (int bid : body) idmap[bid] = f2.newBlock();
    std::vector<std::pair<int, int>> ftPending;
    for (int bid : body) {
        const Block& src = f2.blocks[(size_t)bid];
        Block& nb = f2.blocks[(size_t)idmap[bid]];
        nb.instrs.clear();
        for (const LirInstr& i : src.instrs) nb.instrs.push_back(cloneInstr(i));
        nb.hasTerm = src.hasTerm;
        if (src.hasTerm) nb.term = cloneInstr(src.term);
        if (src.ft >= 0) ftPending.emplace_back(nb.id, src.ft);
        nb.ft = -1;
    }

    for (size_t gi = 0; gi < groups.size(); gi++) {
        const int gbid = groupAt[gi].first;
        const GroupDesc& g = groups[gi];
        std::vector<LirInstr>& ins = f2.blocks[(size_t)idmap[gbid]].instrs;
        bool unbox = true;
        for (int32_t x : gVinputs(gi)) {
            if (!cand.count(x)) {
                unbox = false;
                break;
            }
        }
        if (!unbox) continue;
        for (int h : g.heads) {
            LirInstr& hi = ins[(size_t)h];
            if (hi.op == LIR_LOAD_F64) {
                hi.op = LIR_MOV_F;
                hi.a = mirrors[hi.a];
            }
        }
        ins[(size_t)g.opIdx].srcOp.reset();
        if (g.storeIdx >= 0) {
            LirInstr& st = ins[(size_t)g.storeIdx];
            st.srcOp.reset();
            auto mit = mirrors.find(st.dst);
            if (mit != mirrors.end()) {
                const int32_t fsrc = st.a;
                st.op = LIR_MOV_F;
                st.dst = mit->second;
                st.a = fsrc;
            }
        }
    }

    std::map<int, int> exitBlocks;
    std::function<int(int)> exitFor = [&](int target) {
        auto it = exitBlocks.find(target);
        if (it != exitBlocks.end()) return it->second;
        const int xb = f2.newBlock();
        for (int32_t s : variant) {
            LirInstr st(LIR_STORE_F64);
            st.dst = s;
            st.a = mirrors[s];
            f2.blocks[(size_t)xb].instrs.push_back(st);
        }
        f2.blocks[(size_t)xb].hasTerm = true;
        f2.blocks[(size_t)xb].term = LirInstr(LIR_JMP);
        f2.blocks[(size_t)xb].term.target = target;
        exitBlocks[target] = xb;
        return xb;
    };

    for (int bid : body) {
        const int nbId = idmap[bid];
        if (!f2.blocks[(size_t)nbId].hasTerm) continue;
        const uint8_t top = f2.blocks[(size_t)nbId].term.op;
        if (top != LIR_JMP && top != LIR_BR_IF_NOT && top != LIR_BR_IF && top != LIR_BR_F) {
            continue;
        }
        // 注意：exitFor 会 newBlock（可能重分配 blocks）——不能持有 Block&。
        const int t0 = f2.blocks[(size_t)nbId].term.target;
        const int nt = body.count(t0) ? idmap[t0] : exitFor(t0);
        f2.blocks[(size_t)nbId].term.target = nt;
    }
    for (const auto& fp : ftPending) {
        if (body.count(fp.second)) {
            f2.blocks[(size_t)fp.first].ft = idmap[fp.second];
        } else {
            const Block& ftb = f2.blocks[(size_t)fp.second];
            if (!ftb.hasTerm || ftb.term.op != LIR_JMP) return false;
            const int tgt = ftb.term.target;
            f2.blocks[(size_t)fp.first].ft = exitFor(tgt);
        }
    }

    std::map<int, std::set<int32_t>> liveIn, liveOut;
    f2.computeLiveness(&liveIn, &liveOut);
    std::vector<int32_t> guarded;
    {
        const std::set<int32_t>& hdr = liveIn[lp.header];
        for (int32_t s : cand) {
            if (hdr.count(s)) guarded.push_back(s);
        }
    }
    const int ph = f2.newBlock();
    if (!guarded.empty()) {
        LirInstr g(LIR_GUARD_NUM);
        g.args = guarded;
        g.target = lp.header;
        f2.blocks[(size_t)ph].instrs.push_back(g);
    }
    for (int32_t s : guarded) {
        LirInstr ld(LIR_LOAD_F64);
        ld.dst = mirrors[s];
        ld.a = s;
        f2.blocks[(size_t)ph].instrs.push_back(ld);
    }
    for (const auto& kv : tguard) {
        LirInstr gt(LIR_GUARD_TYPE);
        gt.args = {kv.first};
        gt.pred = kv.second;
        gt.target = lp.header;
        f2.blocks[(size_t)ph].instrs.push_back(gt);
        for (int bid : body) {
            for (LirInstr& ci : f2.blocks[(size_t)idmap[bid]].instrs) {
                if ((ci.op == LIR_INDEX_GET || ci.op == LIR_INDEX_SET) && ci.a == kv.first) {
                    ci.spec_type = (int8_t)kv.second;
                }
            }
        }
    }
    f2.blocks[(size_t)ph].hasTerm = true;
    f2.blocks[(size_t)ph].term = LirInstr(LIR_JMP);
    f2.blocks[(size_t)ph].term.target = idmap[lp.header];

    const std::vector<std::pair<int, int>> entries = f2.loopEntries(lp);
    if (lp.header == f2.entry) {
        f2.entry = ph;
    } else if (entries.empty()) {
        return false;
    }
    for (const auto& p : entries) {
        if (p.first == ph) continue;
        f2.retarget(p.first, lp.header, ph);
    }
    f2.rebuildCfg();
    return true;
}

}  // namespace

int unboxLoops(LirProgram* prog) {
    if (envFlag("QOT_NO_UNBOX", "1")) return 0;
    int total = 0;
    for (LirFunction* f : prog->allFuncsMut()) {
        if (hasSpecialOps(*f)) continue;
        Func2 f2 = fromV1(*f);
        const std::map<int, int> idom = f2.computeIdom();
        std::vector<Loop> loops = f2.naturalLoops(idom);
        if (std::getenv("QOT_DBG_UNBOX")) {
            std::fprintf(stderr, "[loops] %s n=%d\n", f->name.c_str(), (int)loops.size());
            for (const Loop& lp : loops) {
                std::fprintf(stderr, "  header=%d size=%d\n", lp.header, (int)lp.body.size());
            }
        }
        int n = 0;
        for (size_t li = 0; li < loops.size(); li++) {
            bool otherContains = false;
            for (size_t lj = 0; lj < loops.size(); lj++) {
                if (lj == li) continue;
                // Python: `o.body < lp.body` = 别的循环体是 lp 的**真子集**
                // ⇒ lp 内部还有循环 ⇒ lp 不是最内层。判据方向不能反。
                const std::set<int>& inner = loops[lj].body;
                if (inner.size() < loops[li].body.size() &&
                    std::includes(loops[li].body.begin(), loops[li].body.end(),
                                  inner.begin(), inner.end())) {
                    otherContains = true;
                    break;
                }
            }
            if (otherContains) continue;  // 只要最内层
            if (tryUnboxLoop(f2, loops[li], prog->const_pool)) n++;
        }
        if (n) {
            toV1(f2, f);
            total += n;
        }
    }
    return total;
}

int snapshotUserFuncs(LirProgram* prog) {
    prog->fast_snapshots.clear();
    for (auto& kv : prog->funcs) {
        LirFunction& f = kv.second;
        if (f.kind != "user") continue;
        LirFunction g;
        g.name = f.name;
        g.kind = "user";
        g.n_slots_v = f.n_slots_v;
        g.n_slots_f = f.n_slots_f;
        g.n_bind_slots = f.n_bind_slots;
        g.req_names = f.req_names;
        g.name_table = f.name_table;
        g.slot_forms = f.slot_forms;
        for (const LirInstr& i : f.instrs) {
            const uint8_t op = i.op;
            if (op == LIR_LOAD_F64 || op == LIR_STORE_F64 || op == LIR_MOV_F ||
                (op >= LIR_ADD_F && op <= LIR_NEG_F) || op == LIR_RET_F || op == LIR_BR_F) {
                cfgFail("N-04 快照发现 f 槽指令（应只出现在 infer_f64 后）");
            }
            g.instrs.push_back(cloneInstr(i));
        }
        prog->fast_snapshots[f.name] = std::move(g);
    }
    return (int)prog->fast_snapshots.size();
}

int inlineCallsV2(LirProgram* prog) {
    if (envFlag("QOT_NO_INLINE", "1")) return 0;
    std::unordered_map<std::string, LirFunction*> byName;
    for (auto& kv : prog->funcs) {
        if (!kv.second.name.empty()) byName[kv.second.name] = &kv.second;
    }
    int total = 0;
    // inlineableV2 是纯函数，但每个候选点都 fromV1(callee) 全量拷贝才能调用。
    // 缓存 [callee][caller]（被调方内容只在它自己作为 caller 被处理时变化 →
    // 处理该函数时清掉它的整行缓存）。
    std::unordered_map<std::string, std::unordered_map<std::string, bool>> inlineOkCache;
    for (LirFunction* f : prog->allFuncsMut()) {
        inlineOkCache.erase(f->name);
        for (int round = 0; round < kMaxInlineV2Depth; round++) {
            Func2 f2 = fromV1(*f);
            bool done = false;
            int sites = 0;
            // 断点续扫：内联只截断命中块、新块一律追加在块表尾部，因此已扫过的
            // 位置不可能再出现新站点；从头重扫是 O(站点 × 函数长度) 的平方行为。
            size_t scanBid = 0, scanK = 0;
            while (sites < kMaxInlineV2Sites) {
                int tBid = -1, tK = -1;
                int32_t callDst = 0;
                Func2 cf2;
                bool haveCallee = false;
                for (size_t bi = scanBid; bi < f2.blocks.size() && tBid < 0; bi++) {
                    std::vector<LirInstr>& ins = f2.blocks[bi].instrs;
                    const size_t kstart = (bi == scanBid) ? scanK : 0;
                    for (size_t k = kstart; k < ins.size(); k++) {
                        LirInstr& i = ins[k];
                        if (i.op != LIR_CALL_USER || i.no_inline) continue;
                        if (i.func_idx < 0 || i.func_idx >= (int)f2.nameTable.size()) continue;
                        const std::string cname = f2.nameTable[(size_t)i.func_idx];
                        auto it = byName.find(cname);
                        if (it == byName.end() || it->second == f) continue;
                        auto& row = inlineOkCache[cname];
                        auto cit = row.find(f->name);
                        bool ok = false;
                        if (cit != row.end()) {
                            ok = cit->second;
                        } else {
                            Func2 probe = fromV1(*it->second);
                            std::unordered_set<std::string> stk;
                            stk.insert(f->name);
                            ok = inlineableV2(probe, stk);
                            row[f->name] = ok;
                        }
                        if (!ok) {
                            i.no_inline = true;
                            continue;
                        }
                        Func2 cand = fromV1(*it->second);
                        tBid = f2.blocks[bi].id;
                        tK = (int)k;
                        callDst = i.dst;
                        cf2 = std::move(cand);
                        haveCallee = true;
                        break;
                    }
                }
                if (!haveCallee) break;
                if (f2.instrCount() + cf2.instrCount() > kMaxFuncInstrs) {
                    f2.blocks[(size_t)tBid].instrs[(size_t)tK].no_inline = true;
                    break;
                }
                std::unordered_set<std::string> stk;
                stk.insert(f->name);
                inlineOne(f2, tBid, tK, callDst, cf2, stk);
                sites++;
                total++;
                done = true;
                // 命中块已被截断到 tK 条 → 从该位置续扫（等价于跳到下一块）。
                scanBid = (size_t)tBid;
                scanK = (size_t)tK;
            }
            if (done) toV1(f2, f);
            if (!done || sites == 0) break;
        }
    }
    return total;
}

// ---------------------------------------------------------------- S4-PERF
// 调用图递归性判定。边口径：
//   * CALL_USER    —— name_table[func_idx] 精确解析；
//   * CALL_OMETHOD —— 先按 name_table[name_idx]（直译器的函数回退路径），
//                     再按 pred(= 全局 mid) 反查所有同名方法函数（运行期
//                     按 (类, mid) 派发，同 mid 的都可能被命中）；
//   * CALL_DYNAMIC —— 闭包目标运行期才定，保守展开成「全部 MAKE_CLOSURE 目标」。
// 高估（多判递归）只会少做优化，不会出错，故不需要更精细的点到分析。
std::vector<uint8_t> recursiveFuncs(const LirProgram& prog) {
    const std::vector<const LirFunction*> fs = prog.allFuncs();
    const size_t n = fs.size();
    std::vector<uint8_t> rec(n, 0);
    if (n == 0) return rec;

    std::unordered_map<std::string, size_t> id;
    for (size_t k = 0; k < n; k++) id.emplace(fs[k]->name, k);

    auto nameAt = [](const LirFunction& f, int idx) -> const std::string* {
        if (idx < 0 || idx >= (int)f.name_table.size()) return nullptr;
        return &f.name_table[(size_t)idx];
    };

    // 闭包目标全集（CALL_DYNAMIC 的出边）
    std::vector<size_t> cloAll;
    for (size_t k = 0; k < n; k++) {
        for (const LirInstr& ins : fs[k]->instrs) {
            if (ins.op != LIR_MAKE_CLOSURE) continue;
            const std::string* nm = nameAt(*fs[k], ins.func_idx);
            if (nm == nullptr) continue;
            auto it = id.find(*nm);
            if (it != id.end()) cloAll.push_back(it->second);
        }
    }

    // 闭包目标的「直线段回溯」解析：从调用点往回找最近一次写该槽的
    // MAKE_CLOSURE。跨越跳转/分支/标签边界一律放弃（保守：退回全集）。
    auto resolveClo = [&](const LirFunction& f, int at, int32_t slot,
                          std::vector<size_t>& out) -> bool {
        if (slot < 0) return false;
        // 该函数内的标签集合（任何跳转目标都是可能的入口）
        std::vector<uint8_t> label(f.instrs.size(), 0);
        for (const LirInstr& x : f.instrs) {
            if (x.op == LIR_JMP || x.op == LIR_BR_IF || x.op == LIR_BR_IF_NOT ||
                x.op == LIR_BR_F || x.op == LIR_TRY_PUSH) {
                if (x.target >= 0 && x.target < (int)f.instrs.size())
                    label[(size_t)x.target] = 1;
            }
        }
        for (int j = at - 1; j >= 0; j--) {
            const LirInstr& x = f.instrs[(size_t)j];
            if (label[(size_t)j]) return false;         // 可能是外部入口
            if (x.dst == slot) {
                if (x.op != LIR_MAKE_CLOSURE) return false;  // 别的写者 → 放弃
                const std::string* nm = nameAt(f, x.func_idx);
                if (nm == nullptr) return false;
                auto it = id.find(*nm);
                if (it == id.end()) return false;
                out.push_back(it->second);
                return true;
            }
            if (x.op == LIR_JMP || x.op == LIR_RET_V || x.op == LIR_RET_F ||
                x.op == LIR_STOP || x.op == LIR_THROW) {
                return false;                            // 穿越控制流 → 放弃
            }
        }
        return false;
    };

    std::vector<std::vector<size_t>> adj(n);
    for (size_t k = 0; k < n; k++) {
        std::vector<size_t>& out = adj[k];
        const std::vector<LirInstr>& code = fs[k]->instrs;
        for (size_t insIndex = 0; insIndex < code.size(); insIndex++) {
            const LirInstr& ins = code[insIndex];
            if (ins.op == LIR_CALL_USER || ins.op == LIR_CALL_OMETHOD) {
                const std::string* nm = nameAt(
                    *fs[k], ins.op == LIR_CALL_USER ? ins.func_idx : ins.name_idx);
                if (nm != nullptr) {
                    auto it = id.find(*nm);
                    if (it != id.end()) out.push_back(it->second);
                }
                if (ins.op == LIR_CALL_OMETHOD) {
                    for (const auto& cls : prog.objmeta.classes) {
                        for (const auto& mv : cls.methods) {
                            auto mid = prog.objmeta.methodIds.find(mv.first);
                            if (mid == prog.objmeta.methodIds.end()) continue;
                            if (mid->second != ins.pred) continue;
                            auto it = id.find(mv.second);
                            if (it != id.end()) out.push_back(it->second);
                        }
                    }
                }
            } else if (ins.op == LIR_CALL_DYNAMIC) {
                // 运行期目标由闭包槽决定。精确化：在**同一条直线段**内回找
                // 「最近一次写这个槽的 MAKE_CLOSURE」——若是，边只有那一个目标；
                // 否则退回「全部闭包目标」的保守全集。
                //
                // 这条不做正确性判决（判错的代价只是「少优化」），但把最常见
                // 的形态（在同一个函数里建闭包、随即调用）从「指向所有闭包」
                // 收紧成「只指向自己造的那一个」，避免整函数被误判成递归而
                // 丢掉 F64/SSA 的全部收益。
                std::vector<size_t> hit;
                if (resolveClo(*fs[k], (int)insIndex, ins.a, hit)) {
                    for (size_t t : hit) out.push_back(t);
                } else {
                    for (size_t t : cloAll) out.push_back(t);
                }
            }
        }
    }

    // 「从 k 出发能否回到 k」。函数数在单文件量级，逐源点 DFS 足够。
    std::vector<uint8_t> seen(n, 0);
    std::vector<size_t> stack;
    for (size_t s = 0; s < n; s++) {
        for (size_t t : adj[s]) {
            if (t == s) {
                rec[s] = 1;
                break;
            }
        }
        if (rec[s]) continue;
        std::fill(seen.begin(), seen.end(), 0);
        stack.clear();
        seen[s] = 1;
        for (size_t t : adj[s]) stack.push_back(t);
        while (!stack.empty()) {
            const size_t cur = stack.back();
            stack.pop_back();
            if (cur == s) {
                rec[s] = 1;
                break;
            }
            if (seen[cur]) continue;
            seen[cur] = 1;
            for (size_t t : adj[cur]) stack.push_back(t);
        }
    }
    return rec;
}

}  // namespace qotc
