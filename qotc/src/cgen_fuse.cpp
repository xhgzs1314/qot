// QOT C 后端融合发射层：五个融合发射器 + 组操作数/兜底实参/常量除数/内置核心。
//
// 融合纪律（与 Python 逐字节一致）：快臂只做「类型守卫 + 裸 double 运算」，
// 任一守卫失败退回逐条原发射；两条路径对同一输入产出逐位一致（T-44 双路径）。
#include "qotc/cgen.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace qotc {

namespace {

const char* cmpPredText(int pred) {
    switch (pred) {
        case 7: return ">";
        case 8: return "<";
        case 9: return ">=";
        case 10: return "<=";
        case 11: return "==";
        case 12: return "!=";
        default: return nullptr;
    }
}

struct OperandRef {
    bool ok = false;
    std::string expr;
    bool hasGuard = false;
    std::string guard;
};

// Python _operand：X ∈ {LOAD_F64（V 槽取裸值，需 guard）、MOV_F（已是裸
// double，无 guard）、CONST_F64（编译期常数，无 guard）}。
OperandRef operandOf(const Cgen& cg, const std::vector<LirInstr>& ins, int k) {
    const LirInstr& i = ins[(size_t)k];
    OperandRef r;
    if (i.op == LIR_LOAD_F64) {
        const std::string ref = cg.vref(i.a);
        r.ok = true;
        r.expr = ref + ".u.d";
        r.hasGuard = true;
        r.guard = ref;
        return r;
    }
    if (i.op == LIR_MOV_F) {
        r.ok = true;
        r.expr = "f" + std::to_string((int)i.a);
        return r;
    }
    if (i.op == LIR_CONST_F64) {
        r.ok = true;
        r.expr = cLiteralDouble(i.imm);
        return r;
    }
    return r;
}

// 两个组头的 guard 合取；全无需 guard 时返回空串（退化为无条件）。
std::string guardOfPair(const OperandRef& a, const OperandRef& b) {
    std::string s;
    if (a.hasGuard) s += a.guard + ".t == VT_NUM";
    if (b.hasGuard) {
        if (!s.empty()) s += " && ";
        s += b.guard + ".t == VT_NUM";
    }
    return s;
}

bool envIsOne(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr && std::strcmp(v, "1") == 0;
}

}  // namespace

// ---------------------------------------------------------------- 兜底实参

namespace {

// 组头被折成 CONST_F64 后，原常量 V 槽会被死槽消除删掉 → 在 else 分支内
// 就地构造 qotrt_num(imm) 临时量（兜底是冷路径）。
void fallbackArgs(const Cgen& cg, const std::vector<LirInstr>& ins, int k0, int k1,
                  const LirInstr& src, int tag, std::vector<std::string>* pre,
                  std::string* ra, std::string* rb) {
    *ra = cg.va(src.a);
    *rb = cg.va(src.b);
    if (ins[(size_t)k0].op == LIR_CONST_F64) {
        pre->push_back(fmtQotc("    V16 _qg%d_0 = qotrt_num(%s);", tag,
                               cLiteralDouble(ins[(size_t)k0].imm).c_str()));
        *ra = fmtQotc("&_qg%d_0", tag);
    }
    if (ins[(size_t)k1].op == LIR_CONST_F64) {
        pre->push_back(fmtQotc("    V16 _qg%d_1 = qotrt_num(%s);", tag,
                               cLiteralDouble(ins[(size_t)k1].imm).c_str()));
        *rb = fmtQotc("&_qg%d_1", tag);
    }
}

}  // namespace

// ---------------------------------------------------------------- 内置核心

bool Cgen::builtinCore(const std::string& nm, const LirInstr& i,
                       std::string* core) const {
    // N-05（QOT_NO_BICORE=1 关闭）：单参内置/ output argc==1 / push argc==2。
    if (envIsOne("QOT_NO_BICORE")) return false;
    if (nm == "push") {
        if (i.argc == 2) {
            *core = "qotrt_push2";
            return true;
        }
        return false;
    }
    if (nm == "output") {
        if (i.argc == 1) {
            *core = "qotrt_output1";
            return true;
        }
        return false;
    }
    static const std::map<std::string, std::string> kCore1 = {
        {"__iter_len", "qotrt_iter_len1"}, {"__is_number", "qotrt_is_number1"},
        {"glen", "qotrt_glen1"},           {"type", "qotrt_type1"},
        {"gtypes", "qotrt_gtypes1"},       {"strings", "qotrt_strings1"},
        {"numbers", "qotrt_numbers1"},
    };
    auto it = kCore1.find(nm);
    if (it != kCore1.end() && i.argc == 1) {
        *core = it->second;
        return true;
    }
    return false;
}

bool Cgen::constDivisor(const std::vector<LirInstr>& ins, int k, int* out) const {
    // 组头 k 是值为整数的 CONST_F64 时返回该整数（取模常量除数特化）。
    const LirInstr& i = ins[(size_t)k];
    if (i.op != LIR_CONST_F64) return false;
    const double v = i.imm;
    if (!std::isfinite(v)) return false;               // Python int(inf) 会抛
    if (v != std::trunc(v)) return false;
    if (!(-2147483647.0 <= v && v <= 2147483647.0)) return false;
    *out = (int)v;
    return true;
}

// ---------------------------------------------------------------- 裸比较 + 分支

int Cgen::tryFusedCmpBranch(const LirFunction& f, int pc,
                            std::vector<std::string>* out) {
    const std::vector<LirInstr>& ins = f.instrs;
    const int n = (int)ins.size();
    if (pc + 1 >= n || ins[(size_t)pc].op != LIR_CMP_F) return 0;
    const LirInstr& br = ins[(size_t)pc + 1];
    if (br.op != LIR_BR_IF_NOT && br.op != LIR_BR_IF) return 0;
    const LirInstr& cmpI = ins[(size_t)pc];
    if (br.a != cmpI.dst || br.a < 0 || (((uint32_t)br.a) & LIR_GLOBAL_BIT) ||
        isUpvalSlot(br.a)) {
        return 0;
    }
    if (!cmpFusable(f, pc, cmpI.dst)) return 0;
    const char* pred = cmpPredText(cmpI.pred);
    if (pred == nullptr) return 0;
    emitBackedgeTick(br, pc + 1, out);
    std::string cond = fmtQotc("f%d %s f%d", (int)cmpI.a, pred, (int)cmpI.b);
    if (br.op == LIR_BR_IF_NOT) cond = fmtQotc("!(%s)", cond.c_str());
    std::vector<std::string> U;
    emitTryUnwind(br, pc + 1, &U);
    if (!U.empty()) {
        out->push_back(fmtQotc("  if (%s) {", cond.c_str()));
        out->insert(out->end(), U.begin(), U.end());
        out->push_back(fmtQotc("    goto L%d;", br.target));
        out->push_back("  }");
    } else {
        out->push_back(fmtQotc("  if (%s) goto L%d;", cond.c_str(), br.target));
    }
    return 2;
}

// ---------------------------------------------------------------- 未组化比较 + 分支

int Cgen::tryFusedArithBranch(const LirFunction& f, int pc,
                              std::vector<std::string>* out) {
    // 【PROMAX-B2】ARITH_GEN(比较子码 7..12) + 紧邻 BR → 类型检查 + 裸比较 + 跳转。
    const std::vector<LirInstr>& ins = f.instrs;
    const int n = (int)ins.size();
    if (pc + 1 >= n || ins[(size_t)pc].op != LIR_ARITH_GEN) return 0;
    const LirInstr& ai = ins[(size_t)pc];
    if (!(7 <= ai.pred && ai.pred <= 12)) return 0;
    const LirInstr& br = ins[(size_t)pc + 1];
    if ((br.op != LIR_BR_IF_NOT && br.op != LIR_BR_IF) || br.a != ai.dst) return 0;
    if (!cmpFusable(f, pc, ai.dst)) return 0;
    const std::string ra = vref(ai.a), rb = vref(ai.b), rd = vref(ai.dst);
    const char* pred = cmpPredText(ai.pred);
    emitBackedgeTick(br, pc + 1, out);
    std::vector<std::string> U;
    emitTryUnwind(br, pc + 1, &U);
    const char* neg = (br.op == LIR_BR_IF_NOT) ? "!" : "";
    out->push_back(fmtQotc("  if (%s.t == VT_NUM && %s.t == VT_NUM) {", ra.c_str(),
                           rb.c_str()));
    if (!U.empty()) {
        out->push_back(fmtQotc("    if (%s(%s.u.d %s %s.u.d)) {", neg, ra.c_str(), pred,
                               rb.c_str()));
        out->insert(out->end(), U.begin(), U.end());
        out->push_back(fmtQotc("      goto L%d;", br.target));
        out->push_back("    }");
    } else {
        out->push_back(fmtQotc("    if (%s(%s.u.d %s %s.u.d)) goto L%d;", neg,
                               ra.c_str(), pred, rb.c_str(), br.target));
    }
    // 【S3】int 臂：i64 精确比较直跳（lir_cgen._try_fused_arith_branch 同形）
    out->push_back(fmtQotc("  } else if (%s.t == VT_INT && %s.t == VT_INT) {", ra.c_str(),
                           rb.c_str()));
    if (!U.empty()) {
        out->push_back(fmtQotc("    if (%s(%s.u.i %s %s.u.i)) {", neg, ra.c_str(), pred,
                               rb.c_str()));
        out->insert(out->end(), U.begin(), U.end());
        out->push_back(fmtQotc("      goto L%d;", br.target));
        out->push_back("    }");
    } else {
        out->push_back(fmtQotc("    if (%s(%s.u.i %s %s.u.i)) goto L%d;", neg,
                               ra.c_str(), pred, rb.c_str(), br.target));
    }
    out->push_back("  } else {");
    out->push_back(fmtQotc("    qotrt_arith(%d, %s, %s, %s);", ai.pred, va(ai.a).c_str(),
                           va(ai.b).c_str(), va(ai.dst).c_str()));
    out->push_back(fmtQotc("    if (%sqotrt_truthy_str(%s)) goto L%d;", neg,
                           va(ai.dst).c_str(), br.target));
    out->push_back("  }");
    return 2;
}

// ---------------------------------------------------------------- 下标 + 算术融合

int Cgen::tryFusedIdxArith(const LirFunction& f, int pc,
                           std::vector<std::string>* out) {
    if (!doIdxFuse) return 0;
    const std::vector<LirInstr>& ins = f.instrs;
    const int n = (int)ins.size();
    if (pc + 1 >= n) return 0;
    const LirInstr& gi = ins[(size_t)pc];
    const LirInstr& ai = ins[(size_t)pc + 1];
    if (gi.op != LIR_INDEX_GET || ai.op != LIR_ARITH_GEN) return 0;
    if (!(1 <= ai.pred && ai.pred <= 12)) return 0;
    const int32_t X = gi.dst;
    if (X < 0 || (((uint32_t)X) & LIR_GLOBAL_BIT) || isUpvalSlot(X)) return 0;
    if (ai.a != X && ai.b != X) return 0;
    // 被移除的定义不得可达配对外任何 X 读取（SSA 槽复用下 X 常戴多顶帽子）。
    if (defRemovedReachesRead(f, X, pc, std::set<int>{pc, pc + 1})) return 0;
    if (isJumpTarget(f, pc + 1)) return 0;
    const int32_t RO = (ai.a == X) ? ai.b : ai.a;
    const std::string rd = vref(ai.dst);
    const std::string rc = vref(gi.a), rx = vref(gi.b), ro = vref(RO);
    const int tag = pc;
    // 按真实左右序发射（非交换运算的错序修复，见 Python 注释【缺陷修复 0】）。
    const bool idxOnLeft = (ai.a == X);
    const std::string lhs = idxOnLeft ? std::string("_ev->u.d") : ro + ".u.d";
    const std::string rhs = idxOnLeft ? ro + ".u.d" : std::string("_ev->u.d");
    std::string fast;
    if (1 <= ai.pred && ai.pred <= 6) {
        std::string expr;
        if (ai.pred <= 3) {
            const char* op = ai.pred == 1 ? "+" : (ai.pred == 2 ? "-" : "*");
            expr = fmtQotc("%s %s %s", lhs.c_str(), op, rhs.c_str());
        } else {
            const char* fn = ai.pred == 4 ? "qotrt_fdiv"
                                        : (ai.pred == 5 ? "qotrt_fmod_" : "pow");
            expr = fmtQotc("%s(%s, %s)", fn, lhs.c_str(), rhs.c_str());
        }
        fast = fmtQotc("      %s = qotrt_num(%s);", rd.c_str(), expr.c_str());
    } else {
        fast = fmtQotc("      %s = qotrt_bool(%s %s %s);", rd.c_str(), lhs.c_str(),
                       cmpPredText(ai.pred), rhs.c_str());
    }
    const std::string bound =
        unsafeIndex ? std::string("1") : std::string("(_i >= 0 && _i < _a->len)");
    // 【PROMAX-G4】fuse 的 spec 感知：容器 t 检查由 GUARD_TYPE 承担。
    const int spec = gi.spec_type;
    out->push_back(fmtQotc("  { int _fz%d = 0;", tag));
    if (spec == 5) {  // VT_ARR（guard 已证）
        out->push_back(fmtQotc("    if (%s.t == VT_NUM) {", rx.c_str()));
        out->push_back(fmtQotc("      QArr* _a = (QArr*)%s.u.p; int _i = (int)%s.u.d;",
                               rc.c_str(), rx.c_str()));
        out->push_back(fmtQotc("      if (%s) {", bound.c_str()));
        out->push_back("        V16* _ev = &_a->a[_i];");
        out->push_back(fmtQotc("        if (_ev->t == VT_NUM && %s.t == VT_NUM) {",
                               ro.c_str()));
        out->push_back(fast);
        out->push_back(fmtQotc("        _fz%d = 1;", tag));
        out->push_back("        }");
        out->push_back("      }");
        out->push_back("    }");
    } else if (spec == 6) {  // VT_DICT（guard 已证）
        out->push_back(fmtQotc("    if (%s.t == VT_STR) {", rx.c_str()));
        out->push_back(fmtQotc("      QStr* _k = (QStr*)%s.u.p;", rx.c_str()));
        out->push_back(fmtQotc("      V16* _ev = qotrt_dict_find1((QDict*)%s.u.p, "
                               "_k->s, _k->len, %s);",
                               rc.c_str(), keyhashExpr(gi.b, rx).c_str()));
        out->push_back(fmtQotc("      if (_ev == 0) _ev = qotrt_dict_find((QDict*)%s.u.p,"
                               " _k->s, _k->len, %s);",
                               rc.c_str(), keyhashExpr(gi.b, rx).c_str()));
        out->push_back(fmtQotc("      if (_ev != 0 && _ev->t == VT_NUM && %s.t == VT_NUM) {",
                               ro.c_str()));
        out->push_back(fast);
        out->push_back(fmtQotc("        _fz%d = 1;", tag));
        out->push_back("      }");
        out->push_back("    }");
    } else {
        out->push_back(fmtQotc("    if (%s.t == VT_ARR && %s.t == VT_NUM) {", rc.c_str(),
                               rx.c_str()));
        out->push_back(fmtQotc("      QArr* _a = (QArr*)%s.u.p; int _i = (int)%s.u.d;",
                               rc.c_str(), rx.c_str()));
        out->push_back(fmtQotc("      if (%s) {", bound.c_str()));
        out->push_back("        V16* _ev = &_a->a[_i];");
        out->push_back(fmtQotc("        if (_ev->t == VT_NUM && %s.t == VT_NUM) {",
                               ro.c_str()));
        out->push_back(fast);
        out->push_back(fmtQotc("        _fz%d = 1;", tag));
        out->push_back("        }");
        out->push_back("      }");
        out->push_back(fmtQotc("            } else if (%s.t == VT_DICT && %s.t == VT_STR) {",
                               rc.c_str(), rx.c_str()));
        out->push_back(fmtQotc("      QStr* _k = (QStr*)%s.u.p;", rx.c_str()));
        out->push_back(fmtQotc("      V16* _ev = qotrt_dict_find((QDict*)%s.u.p, _k->s,"
                               " _k->len, qotrt_vhash(%s));",
                               rc.c_str(), va(gi.b).c_str()));
        out->push_back(fmtQotc("      if (_ev != 0 && _ev->t == VT_NUM && %s.t == VT_NUM) {",
                               ro.c_str()));
        out->push_back(fast);
        out->push_back(fmtQotc("        _fz%d = 1;", tag));
        out->push_back("      }");
        out->push_back("    }");
    }
    out->push_back(fmtQotc("    if (!_fz%d) {", tag));
    {
        std::vector<std::string> sub = emitIndexGet(gi);
        out->insert(out->end(), sub.begin(), sub.end());
    }
    out->push_back("    }");
    out->push_back(fmtQotc("    if (!_fz%d) {", tag));
    {
        std::vector<std::string> sub = emitArithGen(ai);
        out->insert(out->end(), sub.begin(), sub.end());
    }
    out->push_back("    }");
    out->push_back("  }");
    return 2;
}

// ---------------------------------------------------------------- F64 组双路径

int Cgen::tryF64Group(const LirFunction& f, int pc, std::vector<std::string>* out) {
    // 识别 F64 改写产生的指令组，发射「guard + 通用兜底」双路径；返回消费数。
    //   算术: [X, X, OP_F(src), STORE_F64]  -> 4 条
    //   比较: [X, X, CMP_F(src)]            -> 3 条（+1 若可与分支融合）
    //   取负: [X, NEG_F(src), STORE_F64]    -> 3 条
    const std::vector<LirInstr>& ins = f.instrs;
    const int n = (int)ins.size();
    const auto head = [&](int k) {
        return k >= 0 && k < n &&
               (ins[(size_t)k].op == LIR_LOAD_F64 || ins[(size_t)k].op == LIR_MOV_F ||
                ins[(size_t)k].op == LIR_CONST_F64);
    };
    // ---- 算术（4 条）----
    if (pc + 3 < n && head(pc) && head(pc + 1) &&
        ins[(size_t)pc + 2].op >= LIR_ADD_F && ins[(size_t)pc + 2].op <= LIR_POW_F &&
        ins[(size_t)pc + 3].op == LIR_STORE_F64) {
        // _src_op 优先取组尾 STORE_F64；组身 OP_F 也带（供 MOV_F 窥孔改写后仍能溯源）。
        std::shared_ptr<LirInstr> src = ins[(size_t)pc + 3].srcOp;
        if (!src) src = ins[(size_t)pc + 2].srcOp;
        if (!src || src->op != LIR_ARITH_GEN || !(1 <= src->pred && src->pred <= 6)) {
            return 0;
        }
        const OperandRef ea = operandOf(*this, ins, pc);
        OperandRef eb = operandOf(*this, ins, pc + 1);
        if (!ea.ok || !eb.ok) return 0;
        const int fd = ins[(size_t)pc + 2].dst;
        const int32_t srcD = src->dst;
        std::string expr;
        if (src->pred == 5) {
            int ebConst = 0;
            if (constDivisor(ins, pc + 1, &ebConst)) {
                // 除数是编译期已知整数 → qotrt_fmod_ci（免一次转换/检查）。
                eb.expr = std::to_string(ebConst);
                expr = fmtQotc("qotrt_fmod_ci(%s, %s)", ea.expr.c_str(), eb.expr.c_str());
            } else {
                expr = fmtQotc("qotrt_fmod_(%s, %s)", ea.expr.c_str(), eb.expr.c_str());
            }
        } else if (src->pred <= 3) {
            const char* op = src->pred == 1 ? "+" : (src->pred == 2 ? "-" : "*");
            expr = fmtQotc("%s %s %s", ea.expr.c_str(), op, eb.expr.c_str());
        } else {
            const char* fn = (src->pred == 4) ? "qotrt_fdiv" : "pow";
            expr = fmtQotc("%s(%s, %s)", fn, ea.expr.c_str(), eb.expr.c_str());
        }
        const std::string g = guardOfPair(ea, eb);
        if (g.empty()) {
            out->push_back(fmtQotc("  f%d = %s;", fd, expr.c_str()));
            out->push_back(fmtQotc("  %s = qotrt_num(f%d);", vref(srcD).c_str(), fd));
        } else {
            std::vector<std::string> pre;
            std::string ra, rb;
            fallbackArgs(*this, ins, pc, pc + 1, *src, pc, &pre, &ra, &rb);
            out->push_back(fmtQotc("  if (%s) {", g.c_str()));
            out->push_back(fmtQotc("    f%d = %s;", fd, expr.c_str()));
            out->push_back(fmtQotc("    %s = qotrt_num(f%d);", vref(srcD).c_str(), fd));
            out->push_back("  } else {");
            out->insert(out->end(), pre.begin(), pre.end());
            out->push_back(fmtQotc("    qotrt_arith(%d, %s, %s, %s);", src->pred,
                                   ra.c_str(), rb.c_str(), va(srcD).c_str()));
            out->push_back("  }");
        }
        return 4;
    }
    // ---- 比较（3 条，可与紧随的分支融合成 4 条）----
    if (pc + 2 < n && head(pc) && head(pc + 1) &&
        ins[(size_t)pc + 2].op == LIR_CMP_F && ins[(size_t)pc + 2].srcOp) {
        const std::shared_ptr<LirInstr> src = ins[(size_t)pc + 2].srcOp;
        const OperandRef ea = operandOf(*this, ins, pc);
        const OperandRef eb = operandOf(*this, ins, pc + 1);
        if (!ea.ok || !eb.ok) return 0;
        const int32_t srcD = src->dst;
        const char* pred = cmpPredText(src->pred);
        if (pred == nullptr) return 0;
        const std::string g = guardOfPair(ea, eb);
        // 融合：CMP 结果只被紧随的这条分支读 → 快路径不落地 V16。
        const LirInstr* br = (pc + 3 < n) ? &ins[(size_t)pc + 3] : nullptr;
        if (br != nullptr && (br->op == LIR_BR_IF_NOT || br->op == LIR_BR_IF) &&
            br->a == srcD && cmpFusable(f, pc + 2, srcD)) {
            emitBackedgeTick(*br, pc + 3, out);
            std::string fast =
                fmtQotc("%s %s %s", ea.expr.c_str(), pred, eb.expr.c_str());
            if (br->op == LIR_BR_IF_NOT) fast = fmtQotc("!(%s)", fast.c_str());
            std::vector<std::string> U;
            emitTryUnwind(*br, pc + 3, &U);
            if (g.empty()) {
                if (!U.empty()) {
                    out->push_back(fmtQotc("  if (%s) {", fast.c_str()));
                    out->insert(out->end(), U.begin(), U.end());
                    out->push_back(fmtQotc("    goto L%d;", br->target));
                    out->push_back("  }");
                } else {
                    out->push_back(
                        fmtQotc("  if (%s) goto L%d;", fast.c_str(), br->target));
                }
            } else {
                std::vector<std::string> pre;
                std::string ra, rb;
                fallbackArgs(*this, ins, pc, pc + 1, *src, pc, &pre, &ra, &rb);
                out->push_back(fmtQotc("  if (%s) {", g.c_str()));
                out->push_back(
                    fmtQotc("    if (%s) goto L%d;", fast.c_str(), br->target));
                out->push_back("  } else {");
                out->insert(out->end(), pre.begin(), pre.end());
                out->push_back(fmtQotc("    qotrt_arith(%d, %s, %s, %s);", src->pred,
                                       ra.c_str(), rb.c_str(), va(srcD).c_str()));
                out->push_back(fmtQotc("    if (!qotrt_truthy_str(%s)) goto L%d;",
                                       va(srcD).c_str(), br->target));
                out->push_back("  }");
            }
            return 4;
        }
        if (g.empty()) {
            out->push_back(fmtQotc("  %s = qotrt_bool(%s %s %s);", vref(srcD).c_str(),
                                   ea.expr.c_str(), pred, eb.expr.c_str()));
        } else {
            std::vector<std::string> pre;
            std::string ra, rb;
            fallbackArgs(*this, ins, pc, pc + 1, *src, pc, &pre, &ra, &rb);
            out->push_back(fmtQotc("  if (%s) {", g.c_str()));
            out->push_back(fmtQotc("    %s = qotrt_bool(%s %s %s);", vref(srcD).c_str(),
                                   ea.expr.c_str(), pred, eb.expr.c_str()));
            out->push_back("  } else {");
            out->insert(out->end(), pre.begin(), pre.end());
            out->push_back(fmtQotc("    qotrt_arith(%d, %s, %s, %s);", src->pred,
                                   ra.c_str(), rb.c_str(), va(srcD).c_str()));
            out->push_back("  }");
        }
        return 3;
    }
    // ---- 取负（3 条）----
    if (pc + 2 < n && head(pc) && ins[(size_t)pc + 1].op == LIR_NEG_F &&
        ins[(size_t)pc + 1].srcOp && ins[(size_t)pc + 2].op == LIR_STORE_F64) {
        const std::shared_ptr<LirInstr> src = ins[(size_t)pc + 1].srcOp;
        const OperandRef ea = operandOf(*this, ins, pc);
        if (!ea.ok) return 0;
        const int fd = ins[(size_t)pc + 1].dst;
        const int32_t srcA = src->a;
        const int32_t srcD = src->dst;
        const std::string g = guardOfPair(ea, OperandRef());
        if (g.empty()) {
            out->push_back(fmtQotc("  f%d = -(%s);", fd, ea.expr.c_str()));
            out->push_back(fmtQotc("  %s = qotrt_num(f%d);", vref(srcD).c_str(), fd));
        } else {
            std::vector<std::string> pre;
            std::string ra = va(srcA);
            if (ins[(size_t)pc].op == LIR_CONST_F64) {
                pre.push_back(fmtQotc("    V16 _qg%d_n = qotrt_num(%s);", pc,
                                      cLiteralDouble(ins[(size_t)pc].imm).c_str()));
                ra = fmtQotc("&_qg%d_n", pc);
            }
            out->push_back(fmtQotc("  if (%s) {", g.c_str()));
            out->push_back(fmtQotc("    f%d = -(%s);", fd, ea.expr.c_str()));
            out->push_back(fmtQotc("    %s = qotrt_num(f%d);", vref(srcD).c_str(), fd));
            out->push_back("  } else {");
            out->insert(out->end(), pre.begin(), pre.end());
            out->push_back(fmtQotc("    qotrt_unary(1, %s, %s);", ra.c_str(),
                                   va(srcD).c_str()));
            out->push_back("  }");
        }
        return 3;
    }
    return 0;
}

// ---------------------------------------------------------------- 独占追加

int Cgen::tryAppendPattern(const LirFunction& f, int pc, std::vector<std::string>* out) {
    if (!doAppend) return 0;
    const std::vector<LirInstr>& ins = f.instrs;
    const int n = (int)ins.size();
    const LirInstr& i = ins[(size_t)pc];
    if (i.op != LIR_ARITH_GEN || i.pred != 1) return 0;
    // 位置纪律：acc 必须在【左侧】（串拼接不可交换）。
    if (i.dst == i.a) {
        const int32_t S = i.dst;
        if (S < 0 || (((uint32_t)S) & LIR_GLOBAL_BIT) || isUpvalSlot(S)) return 0;
        if (appendEligible(f).count(S) == 0) return 0;
        emitAppendCall(out, S, i.b, pc);
        return 1;
    }
    if (pc + 1 >= n) return 0;
    const LirInstr& j = ins[(size_t)pc + 1];
    if (j.op != LIR_MOV_V || j.a != i.dst) return 0;
    // 邻接形态：[ARITH(1, D, X, Y), MOV(S, D)]，S ∈ {X, Y}
    const int32_t S = j.dst;
    if (i.a != S && i.b != S) return 0;
    const int32_t D = i.dst;
    if (D < 0 || (((uint32_t)D) & LIR_GLOBAL_BIT) || isUpvalSlot(D) || S < 0 ||
        (((uint32_t)S) & LIR_GLOBAL_BIT) || isUpvalSlot(S)) {
        return 0;
    }
    if (defRemovedReachesRead(f, D, pc, std::set<int>{pc, pc + 1})) return 0;
    if (isJumpTarget(f, pc + 1)) return 0;
    if (appendEligible(f).count(S) == 0) return 0;
    const int32_t rhs = (i.a == S) ? i.b : i.a;
    emitAppendCall(out, S, rhs, pc);
    return 2;
}

void Cgen::emitAppendCall(std::vector<std::string>* out, int32_t sSlot, int32_t rhsSlot,
                          int tag) {
    (void)tag;
    // 双数字（t 字段已是 VT_NUM）→ 裸 u.d 加法；其余 → qotrt_str_ipappend。
    const std::string vs = vref(sSlot), vr = vref(rhsSlot);
    out->push_back(fmtQotc("  if (%s.t == VT_NUM && %s.t == VT_NUM) {", vs.c_str(),
                           vr.c_str()));
    out->push_back(fmtQotc("    %s.u.d = %s.u.d + %s.u.d;", vs.c_str(), vs.c_str(),
                           vr.c_str()));
    // 【S3】int ⊕ int 也是「数值加」（不是字符串追加）：交给 qotrt_arith 的
    // i64 快路径（溢出提升 NUM 与通用路径同源）。与 lir_cgen 逐字节同形。
    out->push_back(fmtQotc("  } else if (%s.t == VT_INT && %s.t == VT_INT) {",
                           vs.c_str(), vr.c_str()));
    out->push_back("    long long _r;");
    out->push_back(fmtQotc("    if (!__builtin_add_overflow(%s.u.i, %s.u.i, &_r)) "
                           "{ %s.u.i = _r; }", vs.c_str(), vr.c_str(), vs.c_str()));
    out->push_back(fmtQotc("    else { qotrt_arith(1, %s, %s, %s); }", va(sSlot).c_str(),
                           va(rhsSlot).c_str(), va(sSlot).c_str()));
    out->push_back("  } else {");
    out->push_back(fmtQotc("    qotrt_str_ipappend(%s, %s);", va(sSlot).c_str(),
                           va(rhsSlot).c_str()));
    out->push_back("  }");
}

}  // namespace qotc
