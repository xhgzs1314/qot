// N-04 双体快速入口（lir_cgen.FastPlanner 的逐条复刻）。
//
// 正确性核心 —— 【全量资格】而非「护栏失败回退」：快入口只有在局部数值证明
// 覆盖函数体全部可执行指令时才生成（前向 must 数据流，汇合取交、循环迭代到
// 不动点），证明覆盖后快入口没有 bail 路径。
#include "qotc/cgen.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace qotc {

namespace {

bool setUpval(int32_t s) { return isUpvalSlot(s); }

using OutPair = std::pair<SlotSet2, SlotSet2>;

OutPair intersectPair(const std::vector<const OutPair*>& preds) {
    OutPair out = *preds[0];
    for (size_t k = 1; k < preds.size(); k++) {
        const OutPair& p = *preds[k];
        for (size_t w = 0; w < out.first.bits.size(); w++) {
            out.first.bits[w] &= p.first.bits[w];
        }
        for (size_t w = 0; w < out.second.bits.size(); w++) {
            out.second.bits[w] &= p.second.bits[w];
        }
        std::set<int32_t> e1, e2;
        std::set_intersection(out.first.extra.begin(), out.first.extra.end(),
                              p.first.extra.begin(), p.first.extra.end(),
                              std::inserter(e1, e1.end()));
        std::set_intersection(out.second.extra.begin(), out.second.extra.end(),
                              p.second.extra.begin(), p.second.extra.end(),
                              std::inserter(e2, e2.end()));
        out.first.extra = std::move(e1);
        out.second.extra = std::move(e2);
    }
    return out;
}

}  // namespace

FastPlanner::FastPlanner(const LirProgram* prog,
                         const std::map<std::string, LirFunction>* snaps)
    : prog_(prog), snaps_(snaps) {
    for (const LirFunction* f : prog->allFuncs()) {
        const std::vector<std::string>& nt = f->name_table;
        for (const LirInstr& i : f->instrs) {
            if (i.op == LIR_CALL_USER && 0 <= i.func_idx && i.func_idx < (int)nt.size()) {
                const std::string& nm = nt[(size_t)i.func_idx];
                if (snaps->count(nm) != 0 && i.argc <= kMaxFastArity) {
                    arities[nm].insert(i.argc);
                }
            }
        }
    }
    solve();
}

void FastPlanner::solve() {
    std::vector<std::pair<std::string, int>> keys;
    for (const auto& kv : arities) {
        for (int a : kv.second) keys.emplace_back(kv.first, a);
    }
    for (const auto& k : keys) {
        eligible[k] = true;
        retNum[k] = true;
    }
    bool changed = true;
    int rounds = 0;
    while (changed && rounds <= 2 * (int)keys.size() + 2) {
        changed = false;
        rounds += 1;
        for (const auto& k : keys) {
            if (!eligible[k] && !retNum[k]) continue;
            bool rnum = false;
            FastPlanInfo info;
            const bool ok = analyze(k.first, k.second, &rnum, &info);
            if (eligible[k] && !ok) {
                eligible[k] = false;
                changed = true;
            }
            if (retNum[k] && !rnum) {
                retNum[k] = false;
                changed = true;
            }
            if (ok) forms[k] = std::move(info);
        }
    }
    for (const auto& k : keys) {
        if (!eligible[k]) forms.erase(k);
    }
}

bool FastPlanner::analyze(const std::string& name, int argc, bool* rnum,
                          FastPlanInfo* out) {
    auto snapIt = snaps_->find(name);
    if (snapIt == snaps_->end()) return false;
    const LirFunction& snap = snapIt->second;
    if ((int)snap.instrs.size() > kMaxFastInstrs) return false;
    // F1/F2：闭包/异常函数不生成快入口（快体只认裸 double）。
    for (const LirInstr& i : snap.instrs) {
        if (i.op == LIR_THROW || i.op == LIR_TRY_PUSH || i.op == LIR_TRY_POP ||
            i.op == LIR_ENV_NEW || i.op == LIR_MAKE_CLOSURE || i.op == LIR_THROWVAL) {
            return false;
        }
        if (setUpval(i.dst) || setUpval(i.a)) return false;
    }
    // 按名缓存块级克隆（分析只读 f2；同函数的不同 arity 键与各轮共享）。
    auto f2It = snapF2.find(name);
    if (f2It == snapF2.end()) {
        f2It = snapF2.emplace(name, fromV1(snap)).first;
    }
    Func2& f2 = f2It->second;
    const int nbind = std::min(argc, snap.n_bind_slots);

    const int nb = (int)f2.blocks.size();
    // b_all：块 id → 指令（含终结器）。
    out->bAll.assign((size_t)nb, std::vector<LirInstr>());
    for (int bid = 0; bid < nb; bid++) {
        const Block& b = f2.blocks[(size_t)bid];
        out->bAll[(size_t)bid] = b.instrs;
        if (b.hasTerm) out->bAll[(size_t)bid].push_back(b.term);
    }
    out->nbind = nbind;

    // ---- 前向 must 数据流：IN[b] = ∩ pred.OUT（entry 注入参数形态）----
    SlotSet2 topSet(snap.n_slots_v);
    std::fill(topSet.bits.begin(), topSet.bits.end(), (uint8_t)1);
    const OutPair top(topSet, topSet);
    std::vector<OutPair> OUT((size_t)nb, top);
    std::vector<OutPair> IN((size_t)nb, top);
    OutPair entryIn(SlotSet2(snap.n_slots_v), SlotSet2(snap.n_slots_v));
    for (int s = 0; s < nbind; s++) entryIn.first.add(s);
    IN[(size_t)f2.entry] = entryIn;
    const std::vector<int> order = f2.rpo();
    bool violated = false;
    bool retNumOk = true;

    bool changed = true;
    while (changed) {
        changed = false;
        for (int bid : order) {
            std::vector<const OutPair*> predsIn;
            for (int p : f2.blocks[(size_t)bid].preds) predsIn.push_back(&OUT[(size_t)p]);
            OutPair newIn;
            if (bid == f2.entry) {
                newIn = entryIn;
            } else if (!predsIn.empty()) {
                newIn = intersectPair(predsIn);
            } else {
                // 不可达块：空集即无读取保障
                newIn = OutPair(SlotSet2(snap.n_slots_v), SlotSet2(snap.n_slots_v));
            }
            IN[(size_t)bid] = newIn;
            if (newIn.first.empty() && newIn.second.empty() && bid != f2.entry &&
                f2.blocks[(size_t)bid].preds.empty()) {
                continue;  // 不可达
            }
            SlotSet2 num = newIn.first;
            SlotSet2 boo = newIn.second;
            for (const LirInstr& i : out->bAll[(size_t)bid]) {
                step(i, &num, &boo, name, &violated, &retNumOk);
                if (violated) return false;
            }
            if (OUT[(size_t)bid].first != num || OUT[(size_t)bid].second != boo) {
                OUT[(size_t)bid] = std::make_pair(num, boo);
                changed = true;
            }
        }
        if (violated) return false;
    }
    out->f2 = f2;
    *rnum = retNumOk;
    return true;
}

void FastPlanner::step(const LirInstr& i, SlotSet2* num, SlotSet2* boo,
                       const std::string& callerName, bool* violated, bool* retNumFlag) {
    // 单指令形态转移。违规置 *violated = true。
    const auto needNum = [&](int32_t s) {
        if (isGlobalSlot(s) || !num->has(s)) *violated = true;
    };
    switch (i.op) {
        case LIR_CONST_VAL: {
            int form = 0;
            const std::vector<LirConstVal>& pool = prog_->const_pool;
            if (i.a >= 0 && i.a < (int)pool.size()) {
                const LirConstVal& v = pool[(size_t)i.a];
                if (v.kind == LirConstVal::Kind::Bool) {
                    form = 2;
                } else if (v.kind == LirConstVal::Kind::Int ||
                           v.kind == LirConstVal::Kind::Float) {
                    form = 1;
                }
            }
            if (form == 1) {
                num->add(i.dst);
                boo->erase(i.dst);
            } else if (form == 2) {
                boo->add(i.dst);
                num->erase(i.dst);
            } else {
                num->erase(i.dst);
                boo->erase(i.dst);
            }
            return;
        }
        case LIR_MOV_V:
            if (num->has(i.a)) {
                num->add(i.dst);
                boo->erase(i.dst);
            } else if (boo->has(i.a)) {
                boo->add(i.dst);
                num->erase(i.dst);
            } else {
                num->erase(i.dst);
                boo->erase(i.dst);
            }
            return;
        case LIR_ARITH_GEN:
            if (1 <= i.pred && i.pred <= 6) {
                needNum(i.a);
                needNum(i.b);
                num->add(i.dst);
                boo->erase(i.dst);
            } else if (7 <= i.pred && i.pred <= 12) {
                needNum(i.a);
                needNum(i.b);
                boo->add(i.dst);
                num->erase(i.dst);
            } else {
                *violated = true;
            }
            return;
        case LIR_UNARY_GEN:
            if (i.pred == 1) {
                needNum(i.a);
                num->add(i.dst);
                boo->erase(i.dst);
            } else if (i.pred == 2) {
                needNum(i.a);
                boo->add(i.dst);
                num->erase(i.dst);
            } else {
                *violated = true;
            }
            return;
        case LIR_BR_IF_NOT:
        case LIR_BR_IF:
            if (!num->has(i.a) && !boo->has(i.a)) *violated = true;
            return;
        case LIR_JMP:
            return;
        case LIR_RET_V:
            if (isGlobalSlot(i.a) || !num->has(i.a)) {
                *retNumFlag = false;
                *violated = true;
            }
            return;
        case LIR_CALL_USER: {
            auto snapIt = snaps_->find(callerName);
            std::string nm;
            if (snapIt != snaps_->end()) {
                const std::vector<std::string>& nt = snapIt->second.name_table;
                if (0 <= i.func_idx && i.func_idx < (int)nt.size()) {
                    nm = nt[(size_t)i.func_idx];
                }
            }
            for (int32_t s : i.args) needNum(s);
            const std::pair<std::string, int> key(nm, i.argc);
            const auto eIt = eligible.find(key);
            const auto rIt = retNum.find(key);
            if (nm.empty() || eIt == eligible.end() || !eIt->second ||
                rIt == retNum.end() || !rIt->second) {
                *violated = true;
                return;
            }
            num->add(i.dst);
            boo->erase(i.dst);
            return;
        }
        case LIR_STOP:
            // 用户函数的 STOP = 返回 null：快入口无 null 形态 → 不资格
            *violated = true;
            return;
        default:
            // f 域指令 / 下标 / 容器 / 内置 / 模块 / require / guard：一律不资格。
            *violated = true;
            return;
    }
}

// ---------------------------------------------------------------- 查询与符号

bool FastPlanner::fastKey(const std::string& name, int argc,
                          std::pair<std::string, int>* key) const {
    const std::pair<std::string, int> k(name, argc);
    auto it = eligible.find(k);
    if (it == eligible.end() || !it->second) return false;
    if (forms.count(k) == 0) return false;
    *key = k;
    return true;
}

std::string FastPlanner::symbol(const std::string& name, int argc) const {
    return fmtQotc("qot_u_%s_fast%d", cSanitizeName(name).c_str(), argc);
}

// ---------------------------------------------------------------- 发射

void FastPlanner::emitDecls(std::vector<std::string>* E) {
    for (const auto& kv : forms) {
        const std::string& nm = kv.first.first;
        const int argc = kv.first.second;
        std::string params;
        for (int k = 0; k < argc; k++) {
            if (k) params += ", ";
            params += fmtQotc("double p%d", k);
        }
        if (argc > 0) params += ", ";
        params += "int depth";
        E->push_back(fmtQotc("%s double %s(%s);", externMode ? "" : "static",
                             symbol(nm, argc).c_str(), params.c_str()));
    }
}

void FastPlanner::emitFastFuncs(std::vector<std::string>* E) {
    for (const auto& kv : forms) {
        emitOne(E, kv.first.first, kv.first.second);
    }
}

void FastPlanner::emitOne(std::vector<std::string>* E, const std::string& name,
                          int argc) {
    auto formIt = forms.find(std::make_pair(name, argc));
    if (formIt == forms.end()) return;
    const FastPlanInfo& info = formIt->second;
    auto snapIt = snaps_->find(name);
    if (snapIt == snaps_->end()) return;
    const LirFunction& snap = snapIt->second;
    std::string params;
    for (int k = 0; k < argc; k++) {
        if (k) params += ", ";
        params += fmtQotc("double p%d", k);
    }
    if (argc > 0) params += ", ";
    params += "int depth";
    E->push_back("");
    E->push_back(fmtQotc("%s double %s(%s) {", externMode ? "" : "static",
                         symbol(name, argc).c_str(), params.c_str()));
    E->push_back("  if (depth > qotrt_max_depth) qotrt_fail_depth(depth);");
    for (int s = 0; s < snap.n_slots_v; s++) E->push_back(fmtQotc("  double q%d = 0.0;", s));
    for (int k = 0; k < info.nbind; k++) E->push_back(fmtQotc("  q%d = p%d;", k, k));
    for (int bid = 0; bid < (int)info.bAll.size(); bid++) {
        E->push_back(fmtQotc("L%d:;", bid));
        for (const LirInstr& i : info.bAll[(size_t)bid]) {
            emitFastInstr(E, i, name);
        }
    }
    E->push_back("}");
}

void FastPlanner::emitFastInstr(std::vector<std::string>* E, const LirInstr& i,
                                const std::string& name) {
    const auto q = [](int32_t s) { return fmtQotc("q%d", (int)s); };
    switch (i.op) {
        case LIR_CONST_VAL: {
            int form = 0;
            const std::vector<LirConstVal>& pool = prog_->const_pool;
            const LirConstVal* cv = nullptr;
            if (i.a >= 0 && i.a < (int)pool.size()) {
                cv = &pool[(size_t)i.a];
                if (cv->kind == LirConstVal::Kind::Bool) {
                    form = 2;
                } else if (cv->kind == LirConstVal::Kind::Int ||
                           cv->kind == LirConstVal::Kind::Float) {
                    form = 1;
                }
            }
            if (form == 0) return;  // 死定义（分析已保证无人读取 None 形态槽）
            if (form == 1) {
                double d = cv->f;
                if (cv->kind == LirConstVal::Kind::Int) {
                    d = cv->big ? std::strtod(cv->bigText.c_str(), nullptr)
                                : (double)cv->i;
                }
                E->push_back(fmtQotc("  %s = %s;", q(i.dst).c_str(),
                                     cLiteralDouble(d).c_str()));
            } else {
                E->push_back(fmtQotc("  %s = %s ? 1.0 : 0.0;", q(i.dst).c_str(),
                                     cv->b ? "true" : "false"));
            }
            return;
        }
        case LIR_MOV_V:
            E->push_back(fmtQotc("  %s = %s;", q(i.dst).c_str(), q(i.a).c_str()));
            return;
        case LIR_ARITH_GEN: {
            if (1 <= i.pred && i.pred <= 6) {
                std::string expr;
                if (i.pred <= 3) {
                    const char* op = i.pred == 1 ? "+" : (i.pred == 2 ? "-" : "*");
                    expr = fmtQotc("%s %s %s", q(i.a).c_str(), op, q(i.b).c_str());
                } else {
                    const char* fn = i.pred == 4 ? "qotrt_fdiv"
                                               : (i.pred == 5 ? "qotrt_fmod_" : "pow");
                    expr = fmtQotc("%s(%s, %s)", fn, q(i.a).c_str(), q(i.b).c_str());
                }
                E->push_back(fmtQotc("  %s = %s;", q(i.dst).c_str(), expr.c_str()));
            } else {
                const char* pred = "None";
                switch (i.pred) {
                    case 7: pred = ">"; break;
                    case 8: pred = "<"; break;
                    case 9: pred = ">="; break;
                    case 10: pred = "<="; break;
                    case 11: pred = "=="; break;
                    case 12: pred = "!="; break;
                    default: break;
                }
                E->push_back(fmtQotc("  %s = (%s %s %s) ? 1.0 : 0.0;", q(i.dst).c_str(),
                                     q(i.a).c_str(), pred, q(i.b).c_str()));
            }
            return;
        }
        case LIR_UNARY_GEN:
            E->push_back(fmtQotc("  %s = -%s;", q(i.dst).c_str(), q(i.a).c_str()));
            return;
        case LIR_BR_IF_NOT:
            E->push_back(fmtQotc("  if (!(%s != 0.0)) goto L%d;", q(i.a).c_str(),
                                 i.target));
            return;
        case LIR_BR_IF:
            E->push_back(fmtQotc("  if (%s != 0.0) goto L%d;", q(i.a).c_str(), i.target));
            return;
        case LIR_JMP:
            E->push_back(fmtQotc("  goto L%d;", i.target));
            return;
        case LIR_RET_V:
            E->push_back(fmtQotc("  return %s;", q(i.a).c_str()));
            return;
        case LIR_CALL_USER: {
            auto snapIt = snaps_->find(name);
            std::string nm;
            if (snapIt != snaps_->end()) {
                const std::vector<std::string>& nt = snapIt->second.name_table;
                if (0 <= i.func_idx && i.func_idx < (int)nt.size()) {
                    nm = nt[(size_t)i.func_idx];
                }
            }
            std::pair<std::string, int> key;
            if (nm.empty() || !fastKey(nm, i.argc, &key)) {
                // 分析已保证可达调用全部命中快入口；防御性到达即编译期报错。
                throw CgenError(fmtQotc("N-04: 快体内出现无快入口的调用 '%s'",
                                        nm.c_str()));
            }
            std::string args;
            for (size_t k = 0; k < i.args.size(); k++) {
                if (k) args += ", ";
                args += q(i.args[k]);
            }
            if (!args.empty()) args += ", ";
            args += "depth + 1";
            E->push_back(fmtQotc("  %s = %s(%s);", q(i.dst).c_str(),
                                 symbol(nm, i.argc).c_str(), args.c_str()));
            return;
        }
        default:
            throw CgenError(fmtQotc("N-04: 快体内出现不支持的指令 op=%d", (int)i.op));
    }
}

}  // namespace qotc
