// M-PERF 收尾二（P3d 最后一刀）：循环 arena 回收插桩（lir_opt.arena_loops 逐条复刻）。
//
// 对逃逸判定通过的循环，在循环头插 ARENA_PUSH、回边与每个出体跳转前插
// ARENA_RESET——运行时把池 bump 指针回滚到循环头快照，轮内切出的 slab 块被
// 下一轮原地覆盖。必须在整个中端最后运行（SSA/窥孔后、generate 前）：快照
// 已拍完（快体不含 ARENA op），此后无人再改写指令流，插桩坐标稳定。
//
// 逐条复刻要点（全部有对应守卫）：
//   * 候选 = JMP target <= pc-2 的回边，按回边 pc 降序处理；
//   * 下标迁移账本（P0-POOL-1）：插桩在 t/j 前插，后续候选的原始下标要换算；
//   * 真实循环体 = [t, j] 中能反向到达回边 j 的指令（排除出体 trampoline 块）；
//   * 否决 1   体含跨轮引用边界指令（CALL_*/REQUIRE/STOP/RET/INDEX_SET/
//              FIELD_SET/特殊 op/callback 内置）；
//   * 否决 1.5 幻影循环两形状律（t∈body；体不得向后跳出候选区）；
//   * 否决 2   pop 后存活的代码读到 arena 块（直线体沿 MOV 链回溯精确判定，
//              branchy 体退化为「曾被染写」）；
//   * 否决 3   mutates_container 内置的内容逃逸检查；
//   * 否决 4   零分配循环（插桩纯亏）；
//   * 出体跳转一律改道尾部 trampoline：[ARENA_RESET, JMP(原target)]。
// 开关：QOT_NO_ARENA=1 整体关闭。
#include "qotc/lir_passes.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "qotc/builtins.h"
#include "qotc/lir2.h"

namespace qotc {

namespace {

bool envOn(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr && std::strcmp(v, "1") == 0;
}

std::string joinFirst5(const std::vector<std::string>& errs) {
    std::string out;
    const int n = std::min<int>(5, (int)errs.size());
    for (int k = 0; k < n; k++) {
        if (k) out += "; ";
        out += errs[(size_t)k];
    }
    return out;
}

// 写指令的染色定性：1=可能产出 arena 块（染）；0=恒数字/bool/无 dst 写（不染）；
// -1=MOV 流写（回溯源）。
int writeKind(const LirInstr& i, const std::vector<std::string>& nt) {
    const uint8_t op = i.op;
    if (op == LIR_MOV_V) return -1;
    if (op == LIR_MAKE_ARRAY || op == LIR_MAKE_DICT || op == LIR_INDEX_GET ||
        op == LIR_ARITH_GEN || op == LIR_UNARY_GEN || op == LIR_MAKE_CLOSURE ||
        op == LIR_ENV_NEW) {
        return 1;
    }
    // M4：字段值/方法返回值 = 任意值（可能持 arena 块引用）→ 染色
    if (op == LIR_FIELD_GET || op == LIR_CALL_OMETHOD) return 1;
    if (op == LIR_CALL_BUILTIN) {
        const std::string nm =
            (i.name_idx >= 0 && i.name_idx < (int32_t)nt.size()) ? nt[(size_t)i.name_idx] : "";
        // 豁免名单 = builtins 的 alloc_free 字段（glen/__iter_len/__is_number
        // 恒数字；output 语句型不写 dst）。
        return allocFreeBuiltinNames().count(nm) ? 0 : 1;
    }
    return 0;  // CONST_VAL / STORE_F64 / 其它 = 恒非 arena
}

bool isSpecialOp(uint8_t op) {
    return op == LIR_THROW || op == LIR_TRY_PUSH || op == LIR_TRY_POP ||
           op == LIR_ENV_NEW || op == LIR_MAKE_CLOSURE || op == LIR_THROWVAL;
}

int arenaLoopsOne(LirFunction* f) {
    std::vector<LirInstr> instrs = f->instrs;  // 工作副本（Python 的 list(instrs) 语义）
    if ((int)instrs.size() < 4) return 0;
    const std::vector<std::string>& nt = f->name_table;

    // ---- 收集候选回边（JMP target <= pc）----
    std::vector<std::pair<int, int>> cands;  // (target, pc)
    for (int pc = 0; pc < (int)instrs.size(); pc++) {
        const LirInstr& i = instrs[(size_t)pc];
        if (i.op == LIR_JMP && i.target >= 0 && i.target <= pc - 2) {
            cands.emplace_back(i.target, pc);
        }
    }
    if (cands.empty()) return 0;
    // 按回边 pc 降序（j0 全异，稳定排序无平局问题）。
    std::stable_sort(cands.begin(), cands.end(),
                     [](const std::pair<int, int>& a, const std::pair<int, int>& b) {
                         return a.second > b.second;
                     });

    auto nmOf = [&](const LirInstr& i) -> std::string {
        if (i.op != LIR_CALL_BUILTIN || i.name_idx < 0 || i.name_idx >= (int32_t)nt.size()) {
            return "";
        }
        return nt[(size_t)i.name_idx];
    };

    auto arenaUseV = [&](const LirInstr& i, std::set<int32_t>* out) {
        // slot_ops 的 useV 原样收（不滤全局位——全局槽同样可能引用 arena 块）。
        for (int32_t s : slotOps(i).useV) out->insert(s);
    };

    auto lastWrite = [&](int32_t slot, int limit) -> int {
        int best = -1;
        for (int pc = 0; pc < limit; pc++) {
            const int32_t d = instrs[(size_t)pc].dst;
            if (d < 0) continue;
            if (d == slot) best = pc;
        }
        return best;
    };

    // 出口点染色：沿 MOV 链回溯到 < limit 的最后写，按写类型定性。
    // 体含内层条件分支时此法不健全——由调用方的 branchy 退化兜底。
    std::function<bool(int32_t, int, const std::set<int32_t>&)> colorAt;
    colorAt = [&](int32_t slot, int limit, const std::set<int32_t>& seen) -> bool {
        if (slot < 0 || seen.count(slot)) return false;
        const int w = lastWrite(slot, limit);
        if (w < 0) return false;
        const LirInstr& i = instrs[(size_t)w];
        if (i.op == LIR_MOV_V) {
            std::set<int32_t> next = seen;
            next.insert(slot);
            return colorAt(i.a, limit, next);
        }
        return writeKind(i, nt) == 1;
    };

    // branchy 退化用的体内染色判定（捕获 body；MOV 链必须追——P0-POOL-1 契约）。
    std::function<bool(int32_t, const std::set<int32_t>&, const std::set<int>*)> bodyDyed;
    bodyDyed = [&](int32_t slot, const std::set<int32_t>& seen,
                   const std::set<int>* bodyPtr) -> bool {
        if (slot < 0 || seen.count(slot) || bodyPtr == nullptr) return false;
        for (int pc : *bodyPtr) {
            const LirInstr& i = instrs[(size_t)pc];
            if (i.dst != slot) continue;
            const int k = writeKind(i, nt);
            if (k == 1) return true;
            if (k == -1) {
                std::set<int32_t> next = seen;
                next.insert(slot);
                if (bodyDyed(i.a, next, bodyPtr)) return true;
            }
        }
        return false;
    };

    // ---- 逐候选判定（按回边 pc 降序）----
    std::vector<int> insAt;  // 下标迁移账本（原始坐标）
    int inserted = 0;
    for (const auto& cand : cands) {
        const int t0 = cand.first, j0 = cand.second;
        int tCnt = 0, jCnt = 0;
        for (int q : insAt) {
            if (q <= t0) tCnt++;
            if (q <= j0) jCnt++;
        }
        const int t = t0 + tCnt;
        const int j = j0 + jCnt;
        if (j >= (int)instrs.size() || instrs[(size_t)j].target != t) {
            continue;  // 迁移后回边失配（防御：不该发生）
        }

        // 真实循环体 = [t, j] 中【能到达回边 j】的指令。
        std::set<int> body{j};
        {
            std::vector<int> work{j};
            while (!work.empty()) {
                const int cur = work.back();
                work.pop_back();
                std::vector<int> preds;
                if (cur - 1 >= t) {
                    const uint8_t pop = instrs[(size_t)(cur - 1)].op;
                    // 顺序前驱：前一条必须不是终结指令（JMP/RET/STOP 无落下边）
                    if (!(pop == LIR_JMP || pop == LIR_RET_V || pop == LIR_RET_F ||
                          pop == LIR_STOP)) {
                        preds.push_back(cur - 1);
                    }
                }
                for (int pc = t; pc <= j; pc++) {
                    const LirInstr& pi = instrs[(size_t)pc];
                    if ((pi.op == LIR_BR_IF_NOT || pi.op == LIR_BR_IF || pi.op == LIR_BR_F ||
                         pi.op == LIR_JMP || pi.op == LIR_GUARD_NUM) &&
                        pi.target == cur && pc != cur) {
                        preds.push_back(pc);
                    }
                }
                for (int p : preds) {
                    if (!body.count(p)) {
                        body.insert(p);
                        work.push_back(p);
                    }
                }
            }
        }

        // 否决 1：体含跨轮引用边界指令。
        bool bad = false;
        // 【S3】「体后仍被读取的槽」（累加器 `+` 的否决判据，见下）
        std::set<int32_t> afterUse;
        {
            int jmax = 0;
            for (int pc : body) jmax = std::max(jmax, pc);
            for (int pc = jmax + 1; pc < (int)instrs.size(); pc++)
                for (int32_t s : slotOps(instrs[(size_t)pc]).useV)
                    if (s >= 0) afterUse.insert(s);
        }
        for (int pc : body) {
            const LirInstr& i = instrs[(size_t)pc];
            const uint8_t op = i.op;
            if (op == LIR_CALL_USER || op == LIR_CALL_DYNAMIC || op == LIR_CALL_MODULE ||
                op == LIR_REQUIRE || op == LIR_STOP || op == LIR_RET_V || op == LIR_RET_F ||
                op == LIR_INDEX_SET || op == LIR_CALL_OMETHOD || op == LIR_FIELD_SET ||
                isSpecialOp(op)) {
                bad = true;
                break;
            }
            // 【S3】累加器形态的 `+`（dst 与某操作数同槽 = `acc = acc + x`）
            // 一律不插桩：op1 可能是字符串拼接，该形态逃得过出口染色（写者
            // 在体内、被 MOV 掩盖 → 判不出「跨轮回滚 → 悬空」）。S3 前它因
            // F64 提升恰好不被插桩（+ → ADD_F → writeKind=0）。
            // 只否决累加器形态：非累加的 `+`（[i, i+1] 之类）照旧插桩，
            // b3a 的回收钉依赖这条。
            if (op == LIR_ARITH_GEN && i.pred == 1 &&
                (i.dst == i.a || i.dst == i.b)) {
                bad = true;
                break;
            }
            if (op == LIR_CALL_BUILTIN && callbackBuiltinNames().count(nmOf(i))) {
                bad = true;
                break;
            }
        }
        if (bad) continue;

        // 否决 1.5（幻影循环）：t ∈ body；体（除回边 j）不得向后跳出候选区。
        if (!body.count(t)) continue;
        bool phantom = false;
        for (int pc : body) {
            if (pc == j) continue;
            const LirInstr& i = instrs[(size_t)pc];
            if ((i.op == LIR_JMP || i.op == LIR_BR_IF_NOT || i.op == LIR_BR_IF ||
                 i.op == LIR_BR_F || i.op == LIR_GUARD_NUM) &&
                !body.count(i.target) && i.target < pc) {
                phantom = true;
                break;
            }
        }
        if (phantom) continue;

        // 否决 2：pop 之后执行的代码若读到 arena 块 → 否决。
        bool branchy = false;
        for (int pc : body) {
            const LirInstr& i = instrs[(size_t)pc];
            if ((i.op == LIR_BR_IF_NOT || i.op == LIR_BR_IF || i.op == LIR_BR_F ||
                 i.op == LIR_GUARD_NUM) &&
                body.count(i.target)) {
                branchy = true;
                break;
            }
        }
        std::set<int32_t> exitSlots;  // pop 后存活代码 use 的槽
        for (int pc = j + 1; pc < (int)instrs.size(); pc++) {
            arenaUseV(instrs[(size_t)pc], &exitSlots);
        }
        for (int pc = t; pc <= j; pc++) {
            if (!body.count(pc)) arenaUseV(instrs[(size_t)pc], &exitSlots);
        }
        bool leaked = false;
        for (int32_t slot : exitSlots) {
            if (slot < 0) continue;
            if (branchy) {
                if (bodyDyed(slot, {}, &body)) {
                    leaked = true;
                    break;
                }
            } else {
                if (colorAt(slot, j + 1, {})) {
                    leaked = true;
                    break;
                }
            }
        }
        if (leaked) continue;

        // 否决 3（容器内容逃逸）：mutates_container 内置把 args[1:] 存进 args[0]。
        for (int pc : body) {
            const LirInstr& i = instrs[(size_t)pc];
            if (i.op != LIR_CALL_BUILTIN || !containerMutatorNames().count(nmOf(i))) continue;
            const std::vector<int32_t>& cargs = i.args;
            if (cargs.size() < 2) continue;
            const int32_t cslot = cargs[0];
            bool cInBody = false;
            for (int q : body) {
                if (instrs[(size_t)q].dst == cslot) {
                    cInBody = true;
                    break;
                }
            }
            bool cEscapes = !cInBody || exitSlots.count(cslot) != 0;
            if (!cEscapes) {
                // 被存进另一容器（链式外溢）同样跨轮。
                for (int q : body) {
                    const LirInstr& qd = instrs[(size_t)q];
                    if (qd.op == LIR_CALL_BUILTIN && containerMutatorNames().count(nmOf(qd)) &&
                        qd.args.size() >= 2) {
                        for (size_t ai = 1; ai < qd.args.size(); ai++) {
                            if (qd.args[ai] == cslot) {
                                cEscapes = true;
                                break;
                            }
                        }
                    }
                    if (cEscapes) break;
                }
            }
            if (!cEscapes) continue;
            for (size_t ai = 1; ai < cargs.size(); ai++) {
                if (bodyDyed(cargs[ai], {}, &body)) {
                    leaked = true;
                    break;
                }
            }
            if (leaked) break;
        }
        if (leaked) continue;

        // 否决 4（零分配循环）：体内不存在任何可能产出 arena 块的写。
        std::set<int32_t> written;
        for (int q : body) {
            const int32_t d = instrs[(size_t)q].dst;
            if (d >= 0) written.insert(d);
        }
        if (!written.empty()) {
            bool anyDyed = false;
            for (int32_t s : written) {
                if (bodyDyed(s, {}, &body)) {
                    anyDyed = true;
                    break;
                }
            }
            if (!anyDyed) continue;
        }

        // ---- 插桩 ----
        // 出体跳转一律改道尾部 trampoline：[ARENA_RESET, JMP(原target)]。
        std::vector<int> tailOps;
        for (int pc : body) {  // std::set 升序 = Python sorted(body)
            const LirInstr& i = instrs[(size_t)pc];
            if ((i.op == LIR_BR_IF_NOT || i.op == LIR_BR_IF || i.op == LIR_BR_F ||
                 i.op == LIR_GUARD_NUM || i.op == LIR_JMP) &&
                !body.count(i.target) && pc != j) {
                if (i.op == LIR_JMP) continue;  // 体 JMP 目标必在体内（防御）
                tailOps.push_back(pc);
            }
        }
        for (int pc : tailOps) {
            const int tgt = instrs[(size_t)pc].target;
            const int pos = (int)instrs.size();
            LirInstr rst(LIR_ARENA_RESET);
            instrs.push_back(rst);
            LirInstr jm(LIR_JMP);
            jm.target = tgt;
            instrs.push_back(jm);
            instrs[(size_t)pc].target = pos;
        }
        std::vector<LirInstr> next;
        next.reserve(instrs.size() + 2);
        std::unordered_map<int, int> shift;
        for (int pc = 0; pc < (int)instrs.size(); pc++) {
            shift[pc] = (int)next.size();
            if (pc == t) next.emplace_back(LIR_ARENA_PUSH);
            if (pc == j) next.emplace_back(LIR_ARENA_RESET);
            next.push_back(instrs[(size_t)pc]);
        }
        for (LirInstr& i : next) {
            if (i.op == LIR_BR_IF_NOT || i.op == LIR_BR_IF || i.op == LIR_BR_F ||
                i.op == LIR_JMP || i.op == LIR_GUARD_NUM) {
                auto it = shift.find(i.target);
                if (it != shift.end()) {
                    i.target = it->second;
                } else {
                    cfgFail("arena 插桩：跳转目标越界 " + std::to_string(i.target));
                }
            }
        }
        f->instrs = next;
        instrs = next;
        inserted += 2 + (int)tailOps.size();
        // 下标迁移账本（原始坐标）：本步在原 t0/j0 两条指令前各插入 1 条。
        insAt.push_back(t0);
        insAt.push_back(j0);
    }
    return inserted;
}

}  // namespace

int arenaLoops(LirProgram* prog) {
    if (envOn("QOT_NO_ARENA")) return 0;
    int total = 0;
    for (LirFunction* f : prog->allFuncsMut()) {
        total += arenaLoopsOne(f);
    }
    const std::vector<std::string> errs = prog->verify();
    if (!errs.empty()) {
        cfgFail("arena 插桩后 LIR 自检失败: " + joinFirst5(errs));
    }
    return total;
}

}  // namespace qotc
