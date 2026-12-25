// QOT native 后端（lir_native.py 的逐条复刻）：LIR → x86-64 AT&T 汇编文本。
//
// 逐字节纪律：与 Python `lir_native.generate_asm()` 逐字节一致（标签序号、
// 行序、空行、历史遗留的寄存器选择都在契约内）。资格分析复用 Cgen /
// FastPlanner（与 C 后端单一真相源，G-2 同律）。
//
// 移植对齐点（Python → C++）：
//   NativeCg.__init__          → NativeCg::NativeCg
//   generate/emit_function     → generate/emitFunction
//   _plan_f_ra (FE4)           → planFRa（块级回向活跃 + 线性扫描 + caller-save）
//   _try_emit_append/_fused_*  → tryEmitAppend/tryEmitFusedCmpBranch/…
//   _try_emit_f64_group        → tryEmitF64Group（v3 窗口融合）
//   emit_fast_funcs/_emit_fast_func → emitFastFuncs/emitFastFunc
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <type_traits>
#include <unordered_map>

#include "qotc/builtins.h"
#include "qotc/native.h"

namespace qotc {
namespace {

// ---- V16 tag（lir_native 顶部常量）----
constexpr int VT_NONE = 0, VT_NULL = 1, VT_BOOL = 2, VT_NUM = 3, VT_STR = 4;
constexpr int VT_ARR = 5, VT_DICT = 6, VT_CLOSURE = 7, VT_ERR = 8, VT_ENV = 9,
              VT_OBJ = 10;
constexpr int VT_INT = 11;  // 【S3】i64 整数（lir_native 同值）

// 【S3】QOT_NUM_LEGACY=1 关闭整数产生（与 lir_native._num_legacy 同判据）
bool numLegacyMode() {
    static const bool on = [] {
        const char* e = std::getenv("QOT_NUM_LEGACY");
        if (e == nullptr) return false;
        const std::string s(e);
        return !s.empty() && s != "0";
    }();
    return on;
}

// N-05 快通道名表（lir_cgen.BUILTIN_CORE1 的本地副本——Python native 侧
// 直接 import 这张 7 项小表，不走 Cg._builtin_core 的 push2/output1 超集）。
const std::map<std::string, std::string>& builtinCore1() {
    static const std::map<std::string, std::string> m = {
        {"__iter_len", "qotrt_iter_len1"}, {"__is_number", "qotrt_is_number1"},
        {"glen", "qotrt_glen1"},           {"type", "qotrt_type1"},
        {"gtypes", "qotrt_gtypes1"},       {"strings", "qotrt_strings1"},
        {"numbers", "qotrt_numbers1"},
    };
    return m;
}

// FE4：f 域 RA 的 callee-saved xmm 池（Win64 xmm6-15）。
const char* const kFraRegs[10] = {"%xmm6",  "%xmm7",  "%xmm8",  "%xmm9",
                                  "%xmm10", "%xmm11", "%xmm12", "%xmm13",
                                  "%xmm14", "%xmm15"};
constexpr int kFraRegCount = 10;

// ---------------------------------------------------------------- ABI
// 汇编后端跟随 **qotc 运行平台** 的调用约定（asm 与 qotrt 库同机链接，
// 跨 ABI 无意义）：Win64 = rcx/rdx/r8/r9 + 32(%rsp) 影子槽、rdi/rsi/xmm6-15
// 为 callee-saved；SysV = rdi/rsi/rdx/rcx/r8（≤6 整参全在寄存器，本后端的
// 调用面最深 5 整参 + xmm0/1，**无栈参**）、rdi/rsi/xmm 全 caller-saved。
// SysV 的 xmm6-15 跨 call 保护由既有 caller-save 包装承担（fraCallLive_）；
// try 函数不做 FRA（emitFunction 入口已排除），抛穿越不吃 RA 值。
#if defined(_WIN32)
constexpr bool kSysV = false;
#else
constexpr bool kSysV = true;
#endif

// 整数类实参寄存器（位置 0..4）。
inline const char* aG64(int i)
{
    static const char* kW[4] = {"%rcx", "%rdx", "%r8", "%r9"};
    static const char* kL[5] = {"%rdi", "%rsi", "%rdx", "%rcx", "%r8"};
    return kSysV ? kL[i] : kW[i];
}
inline const char* aG32(int i)
{
    static const char* kW[4] = {"%ecx", "%edx", "%r8d", "%r9d"};
    static const char* kL[5] = {"%edi", "%esi", "%edx", "%ecx", "%r8d"};
    return kSysV ? kL[i] : kW[i];
}

uint64_t bitsOfDouble(double x) {
    uint64_t u = 0;
    std::memcpy(&u, &x, sizeof(u));
    return u;
}

int r16(int v) { return (v + 15) & ~15; }

// Python `_is_upval/_upval_levels/_upval_idx`（cgen.h 已有同款）。
bool upvalSlotQ(int32_t s) { return s >= 0 && isUpvalSlot(s); }

// Python NativeCg._has_env（静态；不含 clo_index 成员判定——那是 emit_function
// 里的 `or (f.name in self.clo_index)`）。
bool nativeHasEnv(const LirFunction& f) {
    for (const LirInstr& i : f.instrs) {
        if (i.op == LIR_ENV_NEW) return true;
    }
    return !f.cap_names.empty() || f.clo_form;
}

// Python NativeCg._is_ref_slot。
bool isRefSlot(int32_t slot) {
    return upvalSlotQ(slot) ||
           (slot >= 0 && (((uint32_t)slot & LIR_GLOBAL_BIT) != 0));
}

// f 槽 (defs, uses)——到达定义数据流的操作数分类（Python _f_du）。
struct FDu {
    int32_t d[1];
    int nd = 0;
    int32_t u[2];
    int nu = 0;
};

FDu fDu(const LirInstr& i) {
    FDu r;
    const uint8_t op = i.op;
    if (op == LIR_CONST_F64 || op == LIR_LOAD_F64) {
        r.d[r.nd++] = i.dst;
    } else if (op == LIR_MOV_F) {
        r.d[r.nd++] = i.dst;
        r.u[r.nu++] = i.a;
    } else if (op >= LIR_ADD_F && op <= LIR_POW_F) {
        r.d[r.nd++] = i.dst;
        r.u[r.nu++] = i.a;
        r.u[r.nu++] = i.b;
    } else if (op == LIR_NEG_F) {
        r.d[r.nd++] = i.dst;
        r.u[r.nu++] = i.a;
    } else if (op == LIR_STORE_F64) {
        r.u[r.nu++] = i.a;
    } else if (op == LIR_CMP_F) {
        r.u[r.nu++] = i.a;
        r.u[r.nu++] = i.b;
    } else if (op == LIR_RET_F) {
        r.u[r.nu++] = i.a;
    }
    return r;
}

// 帧布局（rsp 相对静态偏移；帧大小 16 对齐，call 点 rsp%16==0）。
struct FrameLayout {
    int arg5 = 32;
    int tempBase = 40;
    int tempSize = 0;
    int fBase = 0;
    int fSize = 0;
    int vBase = 0;
    int vSize = 0;
    int argp = 0, argc = 0, depth = 0, envp = 0, env0 = 0, tkLim = 0, ldbase = 0,
        retp = 0;
    int total = 0;
    int subAmt = 0;

    FrameLayout(int nSlotsV, int nSlotsF, int tempSizeIn) : tempSize(tempSizeIn) {
        fBase = tempBase + r16(tempSize);
        fSize = nSlotsF * 8;
        vBase = fBase + r16(fSize);
        vSize = nSlotsV * 16;
        const int s = vBase + r16(vSize);
        argp = s;
        argc = s + 8;
        depth = s + 12;
        envp = s + 16;
        env0 = s + 24;
        tkLim = s + 32;
        ldbase = s + 40;
        retp = s + 48;
        total = r16(s + 56);
        // Win64：函数入口 rsp%16==8（返回地址已压）——prolog 必须再 sub 掉
        // ≡8 (mod 16) 的量，call 点才回到 rsp%16==0。
        subAmt = total + 8;
    }
    // 槽越界立刻停下并打印槽号：比事后读 core 便宜得多（报告 §5 的建议）。
    int voff(int slot) const {
        if (slot < 0 || slot * 16 >= vSize) {
            std::fprintf(stderr,
                         "[qotc] 内部错误：v 槽 %d 越界（本帧只有 %d 个 v 槽）\n",
                         slot, vSize / 16);
            std::abort();
        }
        return vBase + slot * 16;
    }
    int foff(int slot) const {
        if (slot < 0 || slot * 8 >= fSize) {
            std::fprintf(stderr,
                         "[qotc] 内部错误：f 槽 %d 越界（本帧只有 %d 个 f 槽）\n",
                         slot, fSize / 8);
            std::abort();
        }
        return fBase + slot * 8;
    }
};

class NativeCg {
  public:
    NativeCg(const LirProgram* prog,
             const std::map<std::string, LirFunction>* fastSnaps)
        : prog_(prog), consts_(prog->const_pool) {
        for (const auto& kv : prog->funcs) {
            if (!kv.second.name.empty()) fnByName_[kv.second.name] = &kv.second;
        }
        // v2：cpp 后端发射资产的对齐（N-05 快通道 + 独占追加融合）。
        ana_ = std::make_unique<Cgen>(prog, (const std::map<std::string,
                                                          LirFunction>*)nullptr);
        doAppend_ = ana_->doAppend;
        // FE4：f 域寄存器分配（QOT_NO_FRA=1 关）。
        doFra_ = !envIsOne("QOT_NO_FRA");
        // N-04 双体快速入口（QOT_NO_FCALL=1 关）。
        if (fastSnaps != nullptr && !envIsOne("QOT_NO_FCALL")) {
            fast_ = std::make_shared<FastPlanner>(prog, fastSnaps);
        }
        // 闭包表（与 cgen.plan_closures 同序：按名排序定序）。
        std::set<std::string> names;
        for (const LirFunction* f : prog->allFuncs()) {
            if (nativeHasEnv(*f)) names.insert(f->name);
            const std::vector<std::string>& nt = f->name_table;
            for (const LirInstr& i : f->instrs) {
                if (i.op == LIR_MAKE_CLOSURE && 0 <= i.func_idx &&
                    i.func_idx < (int)nt.size()) {
                    names.insert(nt[(size_t)i.func_idx]);
                }
            }
        }
        int k = 0;
        for (const std::string& nm : names) {
            if (nm.empty()) continue;
            cloIndex_[nm] = k++;
        }
        // 全局槽上界（qot_g 数组尺寸）。
        for (const LirFunction* f : prog->allFuncs()) {
            for (const LirInstr& i : f->instrs) {
                slotsOf(i, &scratch_);
                for (int32_t s : scratch_) {
                    if (s >= 0 && (((uint32_t)s & LIR_GLOBAL_BIT) != 0)) {
                        gUpper_ = std::max(
                            gUpper_, (int)(((uint32_t)s & ~LIR_GLOBAL_BIT)) + 1);
                    }
                }
            }
        }
    }

    // GUI 探测（P6 生产切换）：与 Python index.py 的口径同源——任一函数
    // name_table 有 'vg_' 前缀名即 GUI 程序（链接层要挂 gui_objects）。
    bool usesGui() const {
        auto hasVg = [](const std::vector<std::string>& nt) {
            for (const std::string& n : nt) {
                if (n.compare(0, 3, "vg_") == 0) return true;
            }
            return false;
        };
        for (const auto& kv : prog_->funcs) {
            if (hasVg(kv.second.name_table)) return true;
        }
        return hasVg(prog_->main.name_table);
    }

    std::string generate() {
        ES("# Generated by lir_native.py (QOTNative backend) — DO NOT EDIT");
        ES("\t.text");
        if (gUpper_ > 0) {
            symG_ = lab("GARR");
            ES("\t.bss");
            ES("\t.align 16");
            E("%s:", symG_.c_str());
            E("\t.zero %d", gUpper_ * 16);
            ES("\t.text");
        }
        for (const auto& kv : prog_->funcs) {
            emitFunction(kv.second, /*isMain=*/false);
        }
        emitFunction(prog_->main, /*isMain=*/true);
        emitFastFuncs();
        emitMainCrt();
        emitInitConsts();
        emitTables();
        emitRdata();
        std::string out;
        for (size_t k = 0; k < lines_.size(); k++) {
            if (k) out.push_back('\n');
            out += lines_[k];
        }
        out.push_back('\n');
        if constexpr (kSysV) {
            // 声明无执行栈段（缺省可执行栈已被现代 ld 弃用）。
            out += "\t.section .note.GNU-stack,\"\",@progbits\n";
        }
        // 内部分相位（QOT_DBG_TIME=1 时打印；累加账本一次输出，P3.5 同款纪律）。
        if (dbgTimeOn()) {
            std::fprintf(stderr, "[time] %-12s %8.2f ms\n", "nat_plan",
                         tPlan_);
            std::fprintf(stderr, "[time] %-12s %8.2f ms\n", "nat_win", tWin_);
            std::fprintf(stderr, "[time] %-12s %8.2f ms\n", "nat_emit", tEmit_);
        }
        return out;
    }

  private:
    // ---- 发射原语 ----
    // 模板约束：只接受 varargs 安全的标量（指针/整数/浮点），防止把
    // std::string 传进 varargs 的 UB（对齐 cgen 侧 fmtQotc 纪律）。
    template <typename... A>
    void E(const char* f, A... a) {
        static_assert(
            (... && (std::is_integral<std::decay_t<A>>::value ||
                     std::is_floating_point<std::decay_t<A>>::value ||
                     std::is_pointer<std::decay_t<A>>::value)),
            "E: only varargs-safe scalars (pass c_str() for strings)");
        lines_.push_back(fmtQotc(f, a...));
    }
    void ES(std::string s) { lines_.push_back(std::move(s)); }

    std::string lab(const char* tag) {
        ++labCt_;
        return fmtQotc(".L%s%d", tag, labCt_);
    }

    void rdataQ(const std::string& data, int align, std::string* lidOut) {
        const std::string lid = lab("RD");
        rdata_.emplace_back(lid, data, align);
        if (lidOut) *lidOut = lid;
    }

    static bool envIsOne(const char* name) {
        const char* v = std::getenv(name);
        return v != nullptr && std::strcmp(v, "1") == 0;
    }

    static void slotsOf(const LirInstr& i, std::vector<int32_t>* out) {
        out->clear();
        if (i.op == LIR_GUARD_NUM || i.op == LIR_GUARD_TYPE) {
            out->insert(out->end(), i.args.begin(), i.args.end());
        }
        for (int32_t s : {i.dst, i.a, i.b, i.c}) {
            if (s >= 0) out->push_back(s);
        }
        for (int32_t s : i.args) out->push_back(s);
    }

    // ---- 站区查询（Python site dict；缺失 = Python KeyError → 编译期失败）----
    int siteAt(const std::unordered_map<int, int>& m, int pc) const {
        auto it = m.find(pc);
        if (it == m.end()) {
            throw NativeError("site 缺失（内部分派错位）");
        }
        return it->second;
    }

    // ---- 当前函数状态 ----
    // P5 性能：帧偏移在函数内是常量 → 预计算字符串表查表（emitFunction
    // 开头 buildMemCache；每条指令 2-4 次 slotMem/fMem 的 vsnprintf 免掉）。
    // 返回 const 引用（调用点只 .c_str() 或拼接，零拷贝）。
    const std::string& slotMem(int slot, int off = 0) const {
        if (off == 8) return smem8_[(size_t)slot];
        return smem_[(size_t)slot];
    }
    const std::string& fMem(int slot) const { return fmem_[(size_t)slot]; }

    void buildMemCache(const LirFunction& f, int nv) {
        smem_.resize((size_t)nv);
        smem8_.resize((size_t)nv);
        for (int s = 0; s < nv; s++) {
            smem_[(size_t)s] = fmtQotc("%d(%%rsp)", lay_.voff(s));
            smem8_[(size_t)s] = fmtQotc("%d(%%rsp)", lay_.voff(s) + 8);
        }
        fmem_.resize((size_t)f.n_slots_f);
        for (int s = 0; s < f.n_slots_f; s++) {
            fmem_[(size_t)s] = fmtQotc("%d(%%rsp)", lay_.foff(s));
        }
    }

    const char* fRegGet(int32_t slot) const {
        auto it = fReg_.find(slot);
        return it == fReg_.end() ? nullptr : it->second;
    }

    // ================================================================ 函数流缓存
    // P5 性能收官：cfgBlocks 与「按槽到达定义 IN/OUT」与查询窗口无关——
    // Python 每窗口每槽重跑不动点（240 模块 7.9s 的热点），这里按函数
    // 记忆化。语义逐位不变（不动点解唯一，缓存只免重算）。
    struct WinFlow {
        std::vector<int> gen;                   // 每块最后 def pc（-1 = 无）
        std::vector<std::vector<int32_t>> inS;  // 每块 IN（升序 pc 向量）
        std::vector<std::vector<int32_t>> outS;
    };
    struct FlowCtx {
        std::vector<std::pair<int, int>> blocks;
        std::vector<int32_t> bidOf;
        std::vector<std::vector<int32_t>> succs;  // pc → 后继 pc
        std::vector<std::vector<int32_t>> succB;  // 块 → 后继块
        std::vector<std::vector<int32_t>> predB;  // 块 → 前驱块
        std::unordered_map<int32_t, WinFlow> slotFlow;
    };

    FlowCtx& flowCtxOf(const LirFunction& f) {
        auto it = flowCtx_.find(&f);
        if (it != flowCtx_.end()) return it->second;
        FlowCtx ctx;
        ana_->cfgBlocks(f, &ctx.blocks, &ctx.bidOf, &ctx.succs);
        const size_t nb = ctx.blocks.size();
        const int n = (int)f.instrs.size();
        ctx.succB.resize(nb);
        ctx.predB.resize(nb);
        std::vector<std::set<int>> succBSet(nb), predBSet(nb);
        for (size_t bi = 0; bi < nb; bi++) {
            const int p = ctx.blocks[bi].second - 1;
            for (int32_t t : ctx.succs[(size_t)p]) {
                if (0 <= t && t < n) {
                    succBSet[bi].insert(ctx.bidOf[(size_t)t]);
                }
            }
        }
        for (size_t bi = 0; bi < nb; bi++) {
            ctx.succB[bi].assign(succBSet[bi].begin(), succBSet[bi].end());
            for (int t : succBSet[bi]) predBSet[(size_t)t].insert((int)bi);
        }
        for (size_t bi = 0; bi < nb; bi++) {
            ctx.predB[bi].assign(predBSet[bi].begin(), predBSet[bi].end());
        }
        return flowCtx_.emplace(&f, std::move(ctx)).first->second;
    }

    static bool slotDefsHere(const LirInstr& i, int32_t slot) {
        const FDu du = fDu(i);
        for (int k = 0; k < du.nd; k++) {
            if (du.d[k] == slot) return true;
        }
        return false;
    }

    const WinFlow& slotFlowOf(FlowCtx& ctx, const LirFunction& f,
                              int32_t slot) {
        auto it = ctx.slotFlow.find(slot);
        if (it != ctx.slotFlow.end()) return it->second;
        const size_t nb = ctx.blocks.size();
        WinFlow wf;
        wf.gen.assign(nb, -1);
        wf.inS.resize(nb);
        wf.outS.resize(nb);
        for (size_t bi = 0; bi < nb; bi++) {
            const int st = ctx.blocks[bi].first;
            const int en = ctx.blocks[bi].second;
            for (int p = en - 1; p >= st; p--) {
                if (slotDefsHere(f.instrs[(size_t)p], slot)) {
                    wf.gen[bi] = p;
                    break;
                }
            }
        }
        // 不动点（块升序扫描直至稳定；集合 = 升序 pc 向量，并 = set_union）。
        bool changed = true;
        std::vector<int32_t> ni, no;
        while (changed) {
            changed = false;
            for (size_t bi = 0; bi < nb; bi++) {
                ni.clear();
                for (int q : ctx.predB[bi]) {
                    const std::vector<int32_t>& oq = wf.outS[(size_t)q];
                    std::vector<int32_t> merged;
                    merged.reserve(ni.size() + oq.size());
                    std::set_union(ni.begin(), ni.end(), oq.begin(), oq.end(),
                                   std::back_inserter(merged));
                    ni.swap(merged);
                }
                if (wf.gen[bi] >= 0) {
                    no.assign(1, wf.gen[bi]);
                } else {
                    no = ni;
                }
                if (wf.inS[bi] != ni || wf.outS[bi] != no) {
                    wf.inS[bi] = ni;
                    wf.outS[bi] = no;
                    changed = true;
                }
            }
        }
        return ctx.slotFlow.emplace(slot, std::move(wf)).first->second;
    }

    // ================================================================ FE4 RA
    void planFRa(const LirFunction& f, const std::vector<LirInstr>& instrs) {
        fReg_.clear();
        fraCallLive_.clear();
        const int nf = f.n_slots_f;
        if (nf <= 0) return;
        const int n = (int)instrs.size();
        const FlowCtx& ctx = flowCtxOf(f);
        const std::vector<std::pair<int, int>>& blocks = ctx.blocks;
        const std::vector<int32_t>& bidOf = ctx.bidOf;
        const std::vector<std::vector<int32_t>>& succs = ctx.succs;
        const int nb = (int)blocks.size();
        std::vector<std::set<int32_t>> bUse((size_t)nb), bDef((size_t)nb);
        for (int bi = 0; bi < nb; bi++) {
            const int st = blocks[(size_t)bi].first;
            const int en = blocks[(size_t)bi].second;
            for (int p = st; p < en; p++) {
                const FDu du = fDu(instrs[(size_t)p]);
                for (int k = 0; k < du.nu; k++) {
                    if (bDef[(size_t)bi].count(du.u[k]) == 0) {
                        bUse[(size_t)bi].insert(du.u[k]);
                    }
                }
                for (int k = 0; k < du.nd; k++) bDef[(size_t)bi].insert(du.d[k]);
            }
        }
        std::vector<std::set<int>> bSucc((size_t)nb);
        for (int bi = 0; bi < nb; bi++) {
            const int p = blocks[(size_t)bi].second - 1;
            for (int32_t t : succs[(size_t)p]) {
                if (0 <= t && t < n) {
                    bSucc[(size_t)bi].insert(bidOf[(size_t)t]);
                }
            }
        }
        // ---- 回向活跃数据流 ----
        std::vector<std::set<int32_t>> liveIn((size_t)nb), liveOut((size_t)nb);
        bool changed = true;
        while (changed) {
            changed = false;
            for (int bi = nb - 1; bi >= 0; bi--) {
                std::set<int32_t> lo;
                for (int t : bSucc[(size_t)bi]) {
                    lo.insert(liveIn[(size_t)t].begin(), liveIn[(size_t)t].end());
                }
                std::set<int32_t> li = bUse[(size_t)bi];
                for (int32_t s : lo) {
                    if (bDef[(size_t)bi].count(s) == 0) li.insert(s);
                }
                if (liveOut[(size_t)bi] != lo || liveIn[(size_t)bi] != li) {
                    liveOut[(size_t)bi] = lo;
                    liveIn[(size_t)bi] = li;
                    changed = true;
                }
            }
        }
        // ---- 逐块回扫标记活跃 touch 点 → span ----
        const std::set<int32_t> entryLive =
            nb > 0 ? liveIn[0] : std::set<int32_t>();
        std::unordered_map<int32_t, std::pair<int, int>> spans;  // [min,max]
        for (int bi = 0; bi < nb; bi++) {
            const int st = blocks[(size_t)bi].first;
            const int en = blocks[(size_t)bi].second;
            std::set<int32_t> live = liveOut[(size_t)bi];
            for (int p = en - 1; p >= st; p--) {
                const FDu du = fDu(instrs[(size_t)p]);
                std::set<int32_t> touched = live;
                for (int k = 0; k < du.nu; k++) touched.insert(du.u[k]);
                for (int k = 0; k < du.nd; k++) touched.insert(du.d[k]);
                for (int k = 0; k < du.nu; k++) live.insert(du.u[k]);
                for (int k = 0; k < du.nd; k++) live.erase(du.d[k]);
                for (int32_t s : touched) {
                    if (0 <= s && s < nf && !isRefSlot(s)) {
                        auto it = spans.find(s);
                        if (it == spans.end()) {
                            spans[s] = {p, p};
                        } else {
                            it->second.first = std::min(it->second.first, p);
                            it->second.second = std::max(it->second.second, p);
                        }
                    }
                }
            }
        }
        // ---- 候选过滤 + 线性扫描 ----
        std::vector<std::tuple<int, int, int32_t>> cands;
        for (const auto& kv : spans) {
            if (entryLive.count(kv.first) != 0) continue;  // 入口活跃 → 栈
            cands.emplace_back(kv.second.first, kv.second.second, kv.first);
        }
        if (cands.empty()) return;
        std::sort(cands.begin(), cands.end());
        std::set<int> freeRegs;
        for (int r = 0; r < kFraRegCount; r++) freeRegs.insert(r);
        std::vector<std::pair<int, int>> active;  // [end, reg_idx]
        std::unordered_map<int32_t, int> regIdxOf;
        for (const auto& c : cands) {
            const int start = std::get<0>(c);
            const int end = std::get<1>(c);
            const int32_t s = std::get<2>(c);
            std::vector<std::pair<int, int>> still;
            for (const auto& ae : active) {
                if (ae.first < start) {
                    freeRegs.insert(ae.second);
                } else {
                    still.push_back(ae);
                }
            }
            active = std::move(still);
            if (!freeRegs.empty()) {
                const int r = *freeRegs.begin();
                freeRegs.erase(freeRegs.begin());
                active.emplace_back(end, r);
                regIdxOf[s] = r;
                fReg_[s] = kFraRegs[r];
            }
        }
        // ---- caller-save：每 pc 的「跨调用仍活跃」RA 槽集 ----
        for (int bi = 0; bi < nb; bi++) {
            const int st = blocks[(size_t)bi].first;
            const int en = blocks[(size_t)bi].second;
            std::set<int32_t> live = liveOut[(size_t)bi];
            for (int p = en - 1; p >= st; p--) {
                const FDu du = fDu(instrs[(size_t)p]);
                std::vector<int32_t> la;
                for (int32_t s : live) {
                    if (std::find(du.d, du.d + du.nd, s) == du.d + du.nd &&
                        regIdxOf.count(s) != 0) {
                        la.push_back(s);
                    }
                }
                if (!la.empty()) fraCallLive_[p] = std::move(la);
                for (int k = 0; k < du.nu; k++) live.insert(du.u[k]);
                for (int k = 0; k < du.nd; k++) live.erase(du.d[k]);
            }
        }
    }

    // ---- f 槽 load/store（RA 槽直取/直拷，否则栈载）----
    void fLoad(int32_t slot, const char* xmm) {
        const char* r = fRegGet(slot);
        if (r == nullptr) {
            E("\tmovsd %s, %s", fMem(slot).c_str(), xmm);
        } else if (std::strcmp(r, xmm) != 0) {
            E("\tmovsd %s, %s", r, xmm);
        }
    }

    void fStore(const char* xmm, int32_t slot) {
        const char* r = fRegGet(slot);
        if (r == nullptr) {
            E("\tmovsd %s, %s", xmm, fMem(slot).c_str());
        } else if (std::strcmp(xmm, r) != 0) {
            E("\tmovsd %s, %s", xmm, r);
        }
    }

    // ================================================================ 槽地址
    void addrOf(int32_t slot, const char* reg, bool intoPayload = false) {
        if (slot >= 0 && (((uint32_t)slot & LIR_GLOBAL_BIT) != 0)) {
            E("\tleaq %s(%%rip), %s", symG_.c_str(), reg);
            const int d = (int)(((uint32_t)slot & ~LIR_GLOBAL_BIT)) * 16 +
                          (intoPayload ? 8 : 0);
            if (d != 0) {
                E("\tleaq %d(%s), %s", d, reg, reg);
            }
            return;
        }
        if (upvalSlotQ(slot)) {
            upvalAddr(slot, reg, intoPayload);
            return;
        }
        const int d = lay_.voff(slot) + (intoPayload ? 8 : 0);
        if (d != 0) {
            E("\tleaq %d(%%rsp), %s", d, reg);
        } else {
            E("\tleaq (%%rsp), %s", reg);
        }
    }

    void upvalAddr(int32_t slot, const char* reg, bool intoPayload) {
        const int lv = upvalLevels(slot);
        const int ix = upvalIdx(slot);
        if (curHasEnv_) {
            E("\tmovq %d(%%rsp), %s", lay_.env0, reg);
        } else {
            E("\txorl %s, %s", reg, reg);
        }
        for (int k = 0; k < lv; k++) {
            E("\tmovq 8(%s), %s", reg, reg);  // e = e->parent
        }
        const std::string slow = lab("upslow");
        const std::string done = lab("updone");
        E("\ttestq %s, %s", reg, reg);
        E("\tje %s", slow.c_str());
        E("\tcmpl $%d, (%s)", ix, reg);  // n（int32 @0）vs ix
        E("\tjle %s", slow.c_str());
        // QEnv 布局：n@0 / parent@8 / a[0]@16 —— 槽地址是 16 + ix*16
        // （旧值 8+ix*16 少算一个 V16：ix=0 时取到 parent 字段本身）。
        E("\tleaq %d(%s), %s", 16 + ix * 16, reg, reg);
        E("\tjmp %s", done.c_str());
        E("%s:", slow.c_str());
        E("\tmovq %s, %s", reg, aG64(0));
        E("\tmovl $%d, %s", ix, aG32(1));
        ES("\tcall qotrt_env_at");
        E("\tmovq %%rax, %s", reg);
        E("%s:", done.c_str());
        if (intoPayload) {
            E("\taddq $8, %s", reg);
        }
    }

    void copyV(int32_t srcSlot, int32_t dstSlot) {
        const bool srcRef = isRefSlot(srcSlot);
        const bool dstRef = isRefSlot(dstSlot);
        if (srcRef && dstRef) {
            addrOf(srcSlot, "%r10");
            ES("\tmovq (%r10), %rax");
            ES("\tmovq 8(%r10), %rdx");
            addrOf(dstSlot, "%r11");
            ES("\tmovq %rax, (%r11)");
            ES("\tmovq %rdx, 8(%r11)");
            return;
        }
        if (srcRef) {
            addrOf(srcSlot, "%r10");
            ES("\tmovq (%r10), %rax");
            ES("\tmovq 8(%r10), %rdx");
            E("\tmovq %%rax, %s", slotMem(dstSlot).c_str());
            E("\tmovq %%rdx, %s", slotMem(dstSlot, 8).c_str());
            return;
        }
        if (dstRef) {
            E("\tmovq %s, %%rax", slotMem(srcSlot).c_str());
            E("\tmovq %s, %%rdx", slotMem(srcSlot, 8).c_str());
            addrOf(dstSlot, "%r11");
            ES("\tmovq %rax, (%r11)");
            ES("\tmovq %rdx, 8(%r11)");
            return;
        }
        E("\tmovq %s, %%rax", slotMem(srcSlot).c_str());
        E("\tmovq %s, %%rdx", slotMem(srcSlot, 8).c_str());
        E("\tmovq %%rax, %s", slotMem(dstSlot).c_str());
        E("\tmovq %%rdx, %s", slotMem(dstSlot, 8).c_str());
    }

    void storeVFromRaxRdx(int32_t dstSlot) {
        if (isRefSlot(dstSlot)) {
            addrOf(dstSlot, "%r11");
            ES("\tmovq %rax, (%r11)");
            ES("\tmovq %rdx, 8(%r11)");
            return;
        }
        E("\tmovq %%rax, %s", slotMem(dstSlot).c_str());
        E("\tmovq %%rdx, %s", slotMem(dstSlot, 8).c_str());
    }

    void loadVToRaxRdx(int32_t srcSlot) {
        if (isRefSlot(srcSlot)) {
            addrOf(srcSlot, "%r10");
            ES("\tmovq (%r10), %rax");
            ES("\tmovq 8(%r10), %rdx");
            return;
        }
        E("\tmovq %s, %%rax", slotMem(srcSlot).c_str());
        E("\tmovq %s, %%rdx", slotMem(srcSlot, 8).c_str());
    }

    void storeImmV(int32_t dstSlot, int tag, uint64_t bits) {
        if (isRefSlot(dstSlot)) {
            addrOf(dstSlot, "%r11");
            E("\tmovb $%d, (%%r11)", tag);
            E("\tmovabsq $%llu, %%rax", (unsigned long long)bits);
            ES("\tmovq %rax, 8(%r11)");
            return;
        }
        E("\tmovb $%d, %s", tag, slotMem(dstSlot).c_str());
        E("\tmovabsq $%llu, %%rax", (unsigned long long)bits);
        E("\tmovq %rax, %s", slotMem(dstSlot, 8).c_str());
    }

    void storeNull(int32_t dstSlot) { storeImmV(dstSlot, VT_NULL, 0); }

    void cmpTagJmp(int32_t slot, int tag, const std::string& targetLab) {
        if (isRefSlot(slot)) {
            addrOf(slot, "%r10");
            E("\tcmpb $%d, (%%r10)", tag);
        } else {
            E("\tcmpb $%d, %s", tag, slotMem(slot).c_str());
        }
        E("\tjne %s", targetLab.c_str());
    }

    // ---------------------------------------------------------- 【可鉴符】
    // native（x64 asm）后端不生成静态原生局部量：typed 变量在这里就是 V16 槽。
    // 但**错误契约必须一致** —— typed 整数 ± * 溢出、int_div/int_mod 除零
    // 要和 C++ 裸档/--safe/直译器一样确定性中止。判据同样只认「已证明为原生
    // 整数」的槽（_nativeSlotTypes 由 lower 的传播算出），操作数可以是纯常量槽。
    static bool pureConstSlotOf(const LirFunction& f, int32_t s, int depth = 0) {
        if (depth > 8 || s < 0) return false;
        if (((uint32_t)s) & (LIR_GLOBAL_BIT | LIR_UPVAL_BIT)) return false;
        bool sawDef = false;
        for (const LirInstr& in : f.instrs) {
            if (in.op == LIR_CONST_VAL && in.dst == s) {
                sawDef = true;
                continue;
            }
            if (in.op == LIR_MOV_V && in.dst == s && in.a != s) {
                sawDef = true;
                if (!pureConstSlotOf(f, in.a, depth + 1)) return false;
                continue;
            }
            if (in.dst == s) return false;
        }
        return sawDef;
    }

    NativeType slotNativeType(int32_t s) const {
        if (s < 0) return NativeType::None;
        if (((uint32_t)s) & LIR_GLOBAL_BIT) {
            const int g = (int)(((uint32_t)s) & ~LIR_GLOBAL_BIT);
            if ((size_t)g < prog_->globalNativeTypes.size()) {
                return prog_->globalNativeTypes[(size_t)g];
            }
            return NativeType::None;
        }
        if (curF_ != nullptr && (size_t)s < curF_->nativeSlotTypes.size()) {
            return curF_->nativeSlotTypes[(size_t)s];
        }
        return NativeType::None;
    }

    bool typedIntOperand(int32_t s) const {
        const NativeType t = slotNativeType(s);
        if (t != NativeType::None && isNativeInteger(t)) return true;
        return curF_ != nullptr && pureConstSlotOf(*curF_, s);
    }

    // typed 整数 ± * 的 checked 判定（返回发出守卫的「dst 原生类型」，0 = 不适用）
    NativeType typedArithGuard(const LirInstr& i) const {
        if (i.pred < 1 || i.pred > 3) return NativeType::None;
        const NativeType t = slotNativeType(i.dst);
        if (t == NativeType::None || !isNativeInteger(t)) return NativeType::None;
        if (!typedIntOperand(i.a) || !typedIntOperand(i.b)) return NativeType::None;
        return t;
    }

    bool typedDivGuard(const LirInstr& i, const std::string& nm) const {
        if (nm != "int_div" && nm != "int_mod") return false;
        if (i.args.size() < 2) return false;
        return typedIntOperand(i.args[0]) && typedIntOperand(i.args[1]);
    }

    // ================================================================ 函数
    void emitFunction(const LirFunction& f, bool isMain) {
        const std::string sym =
            isMain ? std::string("qot_main") : "qot_u_" + cSanitizeName(f.name);
        isMain_ = isMain;
        curHasEnv_ = nativeHasEnv(f) || cloIndex_.count(f.name) != 0;
        curHasTry_ = false;
        for (const LirInstr& i : f.instrs) {
            if (i.op == LIR_TRY_PUSH) {
                curHasTry_ = true;
                break;
            }
        }
        nt_ = &f.name_table;
        curF_ = &f;
        const std::vector<LirInstr>& instrs = f.instrs;
        // fid 必须确定性（prog CAS 的 K1）：发射序号（funcs 迭代序稳定）。
        ++nfuncFid_;
        fid_ = nfuncFid_;

        // ---- 站区预算（发射前静态分配）----
        siteArgs_.clear();
        siteRet_.clear();
        siteLd_.clear();
        int off = 40;
        for (int pc = 0; pc < (int)instrs.size(); pc++) {
            const LirInstr& i = instrs[(size_t)pc];
            if (i.op == LIR_CALL_USER || i.op == LIR_CALL_BUILTIN ||
                i.op == LIR_CALL_DYNAMIC || i.op == LIR_CALL_OMETHOD) {
                const int n = std::max(1, (int)i.args.size());
                siteArgs_[pc] = off;
                off += r16(n * 16);
                siteRet_[pc] = off;
                off += 16;
            } else if (i.op == LIR_MAKE_ARRAY || i.op == LIR_MAKE_DICT) {
                siteRet_[pc] = off;
                off += 16;
            } else if (i.op == LIR_TRY_PUSH) {
                siteLd_[pc] = off;
                off += r16(80);
            }
        }
        const int nv = std::max(f.n_slots_v, f.n_bind_slots);
        // FE4：f-RA 规划（try 函数排除——qot_sjmp/ljmp 不保存 xmm6-15）。
        {
            const auto t0 = std::chrono::steady_clock::now();
            if (doFra_ && !curHasTry_) {
                planFRa(f, instrs);
            } else {
                fReg_.clear();
                fraCallLive_.clear();
            }
            tPlan_ += std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - t0)
                          .count();
        }
        lay_ = FrameLayout(nv, f.n_slots_f, off - 40);
        buildMemCache(f, nv);
        const FrameLayout& lay = lay_;

        // ---- 函数头 ----
        ES("");
        ES("\t.align 16");
        E("\t.globl %s", sym.c_str());
        if constexpr (kSysV) {
            E("\t.type %s, @function", sym.c_str());
        } else {
            E("\t.def %s; .scl 2; .type 32; .endef", sym.c_str());
        }
        E("%s:", sym.c_str());
        if constexpr (!kSysV) {
            E("\t.seh_proc %s", sym.c_str());
        }
        if (lay.total > 4096) {
            if constexpr (kSysV) {
                // Linux 内核按缺页自动长栈，无需要求栈探测。
                E("\tsubq $%d, %%rsp", lay.subAmt);
            } else {
                E("\tmovl $%d, %%eax", lay.subAmt);
                // MinGW libgcc 的栈探测符号是三下划线（C 名 __chkstk_ms 前再补 _）
                ES("\tcall ___chkstk_ms");
                ES("\tsubq %rax, %rsp");
                E("\t.seh_stackalloc %d", lay.subAmt);
            }
        } else {
            E("\tsubq $%d, %%rsp", lay.subAmt);
            if constexpr (!kSysV) {
                E("\t.seh_stackalloc %d", lay.subAmt);
            }
        }
        if constexpr (!kSysV) {
            ES("\t.seh_endprologue");
        }
        // 状态槽 —— retp 必须最先存（深度护栏重载 %ecx 会毁掉入口 ret 指针）。
        E("\tmovq %s, %d(%%rsp)", aG64(0), lay.retp);
        E("\tmovq %s, %d(%%rsp)", aG64(1), lay.argp);
        E("\tmovl %s, %d(%%rsp)", aG32(2), lay.argc);
        if (!isMain) {
            E("\tmovl %s, %d(%%rsp)", aG32(3), lay.depth);
            const std::string lOk = lab("depth_ok");
            E("\tmovl %d(%%rsp), %s", lay.depth, aG32(0));
            E("\tcmpl qotrt_max_depth(%rip), %s", aG32(0));
            E("\tjle %s", lOk.c_str());
            E("\tmovl %d(%%rsp), %s", lay.depth, aG32(0));
            ES("\tcall qotrt_fail_depth");
            E("%s:", lOk.c_str());
        }
        if (curHasEnv_) {
            // envp = 第 5 参（Win64 被调视角 [入口rsp+40]，sub 后 =
            // [rsp+sub_amt+40]；SysV 走 r8 寄存器）
            if constexpr (kSysV) {
                E("\tmovq %s, %%rax", aG64(4));
            } else {
                E("\tmovq %d(%%rsp), %%rax", lay.subAmt + 40);
            }
            E("\tmovq %%rax, %d(%%rsp)", lay.envp);
            ES("\txorl %eax, %eax");
            E("\tmovq %%rax, %d(%%rsp)", lay.env0);
        }
        // T1：tk_lim = qotrt_tick_limit（函数头快照）
        ES("\tmovq qotrt_tick_limit(%rip), %rax");
        E("\tmovq %%rax, %d(%%rsp)", lay.tkLim);
        if (curHasTry_) {
            ES("\tmovq qotrt_landings(%rip), %rax");
            E("\tmovq %%rax, %d(%%rsp)", lay.ldbase);
        }
        // v 槽清零（16B 全零 = t=VT_NONE + payload=null）
        if (nv > 0) {
            ES("\txorl %eax, %eax");
            ES("\tmovq %rax, %rdx");
            for (int s = 0; s < nv; s++) {
                E("\tmovq %%rax, %s", slotMem(s).c_str());
                E("\tmovq %%rdx, %s", slotMem(s, 8).c_str());
            }
        }
        // f 槽清零
        if (f.n_slots_f > 0) {
            ES("\txorl %eax, %eax");
            for (int s = 0; s < f.n_slots_f; s++) {
                E("\tmovq %%rax, %s", fMem(s).c_str());
            }
        }
        // 形参绑定：nbind = min(argc, nb)；if (nbind > k) s_k = args[k]
        const int nb = f.n_bind_slots;
        if (!isMain && nb > 0) {
            for (int k = 0; k < nb; k++) {
                const std::string lSkip = lab("bind");
                E("\tcmpl $%d, %d(%%rsp)", k, lay.argc);
                E("\tjle %s", lSkip.c_str());
                E("\tmovq %d(%%rsp), %%r10", lay.argp);
                E("\tmovq %d(%%r10), %%rax", k * 16);
                E("\tmovq %d(%%r10), %%rdx", k * 16 + 8);
                E("\tmovq %%rax, %s", slotMem(k).c_str());
                E("\tmovq %%rdx, %s", slotMem(k, 8).c_str());
                E("%s:", lSkip.c_str());
            }
        }

        // ---- 指令流（每个 pc 一个标签；循环改步进式融合消费）----
        tryStack_.clear();
        // 【F-EXDEPTH】运行期着陆点深度（异常边视为 landing 处已摘帧）：块布局
        // 会把分支里的 throw 排到 TRY_POP 之后，线性深度在那种冷块上会多摘一层。
        depths_ = f.runtimeDepths();
        if (depths_.size() < instrs.size() + 1) depths_.resize(instrs.size() + 1, 0);
        depthsLin_.assign(instrs.size() + 1, 0);
        {
            int dlin = 0;
            for (size_t p = 0; p <= instrs.size(); p++) {
                depthsLin_[p] = dlin;
                if (p < instrs.size()) {
                    if (instrs[p].op == LIR_TRY_PUSH) {
                        dlin += 1;
                    } else if (instrs[p].op == LIR_TRY_POP && dlin > 0) {
                        dlin -= 1;
                    }
                }
            }
        }
        // f 组融合的精确防御预扫：每 f 槽的读取点表。
        fReaders_.clear();
        for (int pc = 0; pc < (int)instrs.size(); pc++) {
            const FDu du = fDu(instrs[(size_t)pc]);
            for (int k = 0; k < du.nu; k++) {
                fReaders_[du.u[k]].push_back(pc);
            }
        }
        int pc = 0;
        const int nInstr = (int)instrs.size();
        const auto tEmit0 = std::chrono::steady_clock::now();
        while (pc < nInstr) {
            E(".L%d_%d:", fid_, pc);
            // FE4 caller-save 包装：本 pc 的发射先进侧缓冲。
            std::vector<std::string> body;
            lines_.swap(body);
            // 融合优先序（cpp 同款）：独占追加 → CMP+BR（B1）→
            // ARITH(比较子码)+BR（B2）→ f 组窗口 → 通用逐条。
            int consumed = doAppend_ ? tryEmitAppend(f, instrs, pc) : 0;
            if (consumed == 0) {
                consumed = tryEmitFusedCmpBranch(f, instrs, pc);
            }
            if (consumed == 0) {
                consumed = tryEmitFusedArithBranch(f, instrs, pc);
            }
            if (consumed == 0) {
                consumed = tryEmitF64Group(f, instrs, pc);
            }
            if (consumed == 0) {
                emitInstr(instrs[(size_t)pc], pc);
                consumed = 1;
            }
            lines_.swap(body);
            auto clIt = fraCallLive_.find(pc);
            if (clIt != fraCallLive_.end() && !clIt->second.empty()) {
                bool hasLiveCall = false;
                for (const std::string& ln : body) {
                    const char* p = ln.c_str();
                    while (*p == ' ' || *p == '\t') p++;
                    if (std::strncmp(p, "call ", 5) == 0) {
                        const char* tgt = p + 5;
                        if (std::strcmp(tgt, "qotrt_fail_timeout") != 0 &&
                            std::strcmp(tgt, "qotrt_fail_depth") != 0 &&
                            std::strcmp(tgt, "qotrt_throw") != 0) {
                            hasLiveCall = true;
                            break;
                        }
                    }
                }
                if (hasLiveCall) {
                    for (int32_t s : clIt->second) {
                        E("\tmovsd %s, %s", fRegGet(s), fMem(s).c_str());
                    }
                    for (std::string& ln : body) lines_.push_back(std::move(ln));
                    for (int32_t s : clIt->second) {
                        E("\tmovsd %s, %s", fMem(s).c_str(), fRegGet(s));
                    }
                    pc += consumed;
                    continue;
                }
            }
            for (std::string& ln : body) lines_.push_back(std::move(ln));
            pc += consumed;
        }
        // 尾部兜底（不可达；防 fallthrough 出函数）
        tEmit_ += std::chrono::duration<double, std::milli>(
                      std::chrono::steady_clock::now() - tEmit0)
                      .count();
        if (isMain) {
            E(".L%d_stop:", fid_);
        }
        emitRetNull();
        E("\taddq $%d, %%rsp", lay.subAmt);
        ES("\tret");
        if constexpr (!kSysV) {
            ES("\t.seh_endproc");
        }
    }

    void emitRetNull() {
        if (curHasTry_) {
            restoreLandings();
        }
        ES("\txorl %eax, %eax");
        ES("\tmovq %rax, %rdx");
        E("\tmovq %d(%%rsp), %%rcx", lay_.retp);
        ES("\tmovq %rax, (%rcx)");
        ES("\tmovq %rdx, 8(%rcx)");
    }

    // Python _need_unwind_jump：跳转跨越 try 边界 → 摘除途中着陆点。
    // 【F-EXDEPTH】摘除层数 = min(线性深度差, 运行期深度差)（与 cgen 同律）：
    // 冷块（throw 尾）被布局排到 TRY_POP 之后时，线性模型会误判成离开 try 区
    // 而多摘一层；取 min 既挡住过度摘除，又保证绝不比旧口径多摘。
    void needUnwindJump(const LirInstr& i, int pc) {
        if (tryStack_.empty()) return;
        const int ns = (int)depths_.size();
        const int nl = (int)depthsLin_.size();
        const int s = pc >= 0 ? pc : 0;
        const int t = i.target >= 0 ? i.target : 0;
        const int curLin = s < nl ? depthsLin_[(size_t)s] : 0;
        const int tgtLin = t < nl ? depthsLin_[(size_t)t] : 0;
        const int curRt = s < ns ? depths_[(size_t)s] : 0;
        const int tgtRt = t < ns ? depths_[(size_t)t] : 0;
        int pops = curLin - tgtLin;
        if (pops < 0) pops = 0;
        const int popsRt = curRt > tgtRt ? curRt - tgtRt : 0;
        if (popsRt < pops) pops = popsRt;
        const int avail = (int)tryStack_.size();
        if (pops > avail) pops = avail;
        for (int k = 0; k < pops; k++) {
            const int pushPc = tryStack_[(size_t)(avail - 1 - k)];
            const int ld = siteAt(siteLd_, pushPc);
            E("\tmovq %d(%%rsp), %%rax", ld + 64);
            ES("\tmovq %rax, qotrt_landings(%rip)");
        }
    }

    // ---------------------------------------------------------- v2 独占追加
    int tryEmitAppend(const LirFunction& f, const std::vector<LirInstr>& ins,
                      int pc) {
        const LirInstr& i = ins[(size_t)pc];
        if (i.op != LIR_ARITH_GEN || i.pred != 1) return 0;
        int32_t S = 0, rhs = 0;
        int n = 0;
        // 位置纪律（cpp 同款）：acc 必须在左侧（拼接不可交换）。
        if (i.dst == i.a) {
            S = i.dst;
            rhs = i.b;
            n = 1;
        } else {
            // 邻接形态守卫（cpp 同款逐条）：
            if (pc + 1 >= (int)ins.size()) return 0;
            const LirInstr& j = ins[(size_t)(pc + 1)];
            if (j.op != LIR_MOV_V || j.a != i.dst) return 0;
            S = j.dst;
            if (i.a != S && i.b != S) return 0;
            const int32_t D = i.dst;
            if (D < 0 || (((uint32_t)D & LIR_GLOBAL_BIT) != 0) || upvalSlotQ(D) ||
                S < 0 || (((uint32_t)S & LIR_GLOBAL_BIT) != 0) || upvalSlotQ(S)) {
                return 0;
            }
            std::set<int> pairPcs{pc, pc + 1};
            if (ana_->defRemovedReachesRead(f, D, pc, pairPcs)) return 0;
            if (ana_->isJumpTarget(f, pc + 1)) return 0;
            rhs = (i.a == S) ? i.b : i.a;
            n = 2;
        }
        if (S < 0 || (((uint32_t)S & LIR_GLOBAL_BIT) != 0) || upvalSlotQ(S)) {
            return 0;
        }
        if (ana_->appendEligible(f).count(S) == 0) return 0;
        // ---- 发射：NUM+NUM 内联裸加，否则 qotrt_str_ipappend(&S, &rhs) ----
        const std::string lSlow = lab("aps");
        const std::string lDone = lab("apd");
        E("\tcmpb $%d, %s", VT_NUM, slotMem(S).c_str());
        E("\tjne %s", lSlow.c_str());
        if (isRefSlot(rhs)) {
            addrOf(rhs, "%r10");
            E("\tcmpb $%d, (%%r10)", VT_NUM);
        } else {
            E("\tcmpb $%d, %s", VT_NUM, slotMem(rhs).c_str());
        }
        E("\tjne %s", lSlow.c_str());
        E("\tmovsd %s, %%xmm0", slotMem(S, 8).c_str());
        if (isRefSlot(rhs)) {
            ES("\taddsd 8(%r10), %xmm0");
        } else {
            E("\taddsd %s, %%xmm0", slotMem(rhs, 8).c_str());
        }
        E("\tmovsd %%xmm0, %s", slotMem(S, 8).c_str());
        E("\tjmp %s", lDone.c_str());
        E("%s:", lSlow.c_str());
        // 【S3】INT+INT 必须是数值加：ipappend 只认 NUM/NUM（INT 会落到拼接）
        const std::string lStr = lab("apst");
        E("\tcmpb $%d, %s", VT_INT, slotMem(S).c_str());
        E("\tjne %s", lStr.c_str());
        addrOf(rhs, aG64(2));
        E("\tcmpb $%d, (%s)", VT_INT, aG64(2));
        E("\tjne %s", lStr.c_str());
        E("\tmovl $1, %s", aG32(0));
        E("\tleaq %s, %s", slotMem(S).c_str(), aG64(1));
        E("\tleaq %s, %s", slotMem(S).c_str(), aG64(3));
        ES("\tcall qotrt_arith");
        E("\tjmp %s", lDone.c_str());
        E("%s:", lStr.c_str());
        E("\tleaq %s, %s", slotMem(S).c_str(), aG64(0));
        addrOf(rhs, aG64(1));
        ES("\tcall qotrt_str_ipappend");
        E("%s:", lDone.c_str());
        return n;
    }

    // ---------------------------------------------------------- 回边 tick（T1）
    void emitBackedgeTick(const LirInstr& i, int pc) {
        if (i.target > pc) return;
        const std::string lOk = lab("tkok");
        E("\tcmpq $0, %d(%%rsp)", lay_.tkLim);
        E("\tjl %s", lOk.c_str());
        ES("\taddq $1, qotrt_ticks(%rip)");
        ES("\tmovq qotrt_ticks(%rip), %rax");
        E("\tcmpq %d(%%rsp), %%rax", lay_.tkLim);
        E("\tjle %s", lOk.c_str());
        // 除数放 r11 —— cqto 会把符号扩展写进 rdx（idivq 除数勿放 rdx）。
        E("\tmovq %d(%%rsp), %s", lay_.tkLim, aG64(0));
        E("\tmovq %s, %%rax", aG64(0));
        ES("\tmovabsq $200000, %r11");
        ES("\tcqto");
        ES("\tidivq %r11");
        E("\tmovq %rax, %s", aG64(0));
        ES("\tcall qotrt_fail_timeout");
        E("%s:", lOk.c_str());
    }

    // ---------------------------------------------------------- v2 比较+分支
    void fusedBrJcc(int pred, bool negate, const std::string& target) {
        if (pred == 7) {  // a > b：dst=a
            ES("\tucomisd %xmm1, %xmm0");
            E("\t%s %s", negate ? "jbe" : "ja", target.c_str());
        } else if (pred == 8) {  // a < b：dst=b
            ES("\tucomisd %xmm0, %xmm1");
            E("\t%s %s", negate ? "jbe" : "ja", target.c_str());
        } else if (pred == 9) {  // a >= b：dst=a
            ES("\tucomisd %xmm1, %xmm0");
            E("\t%s %s", negate ? "jb" : "jae", target.c_str());
        } else if (pred == 10) {  // a <= b：dst=b
            ES("\tucomisd %xmm0, %xmm1");
            E("\t%s %s", negate ? "jb" : "jae", target.c_str());
        } else if (pred == 11) {  // ==
            if (negate) {  // != 或 unordered → 跳
                ES("\tucomisd %xmm1, %xmm0");
                E("\tjp %s", target.c_str());
                E("\tjne %s", target.c_str());
            } else {
                const std::string lF = lab("cmpb");
                ES("\tucomisd %xmm1, %xmm0");
                E("\tjp %s", lF.c_str());
                E("\tje %s", target.c_str());
                E("%s:", lF.c_str());
            }
        } else {  // 12 !=（含 unordered）
            if (negate) {
                const std::string lF = lab("cmpb");
                ES("\tucomisd %xmm1, %xmm0");
                E("\tjp %s", lF.c_str());
                E("\tje %s", target.c_str());
                E("%s:", lF.c_str());
            } else {
                ES("\tucomisd %xmm1, %xmm0");
                E("\tjp %s", target.c_str());
                E("\tjne %s", target.c_str());
            }
        }
    }

    void loadVPayload(int32_t src, const char* xmm) {
        if (isRefSlot(src)) {
            addrOf(src, "%r10");
            E("\tmovsd 8(%%r10), %s", xmm);
        } else {
            E("\tmovsd %s, %s", slotMem(src, 8).c_str(), xmm);
        }
    }

    int tryEmitFusedCmpBranch(const LirFunction& f,
                              const std::vector<LirInstr>& ins, int pc) {
        // 【PROMAX-B1】CMP_F + 紧邻 BR 融合。
        if (pc + 1 >= (int)ins.size()) return 0;
        const LirInstr& cmpI = ins[(size_t)pc];
        if (cmpI.op != LIR_CMP_F) return 0;
        const LirInstr& br = ins[(size_t)(pc + 1)];
        if (br.op != LIR_BR_IF_NOT && br.op != LIR_BR_IF) return 0;
        const int32_t vd = cmpI.dst;
        if (br.a != vd || vd < 0 || (((uint32_t)vd & LIR_GLOBAL_BIT) != 0) ||
            upvalSlotQ(vd)) {
            return 0;
        }
        if (!ana_->cmpFusable(f, pc, vd)) return 0;
        if (!(7 <= cmpI.pred && cmpI.pred <= 12)) return 0;
        emitBackedgeTick(br, pc + 1);
        needUnwindJump(br, pc + 1);
        fLoad(cmpI.a, "%xmm0");
        fLoad(cmpI.b, "%xmm1");
        fusedBrJcc(cmpI.pred, br.op == LIR_BR_IF_NOT,
                   fmtQotc(".L%d_%d", fid_, br.target));
        return 2;
    }

    int tryEmitFusedArithBranch(const LirFunction& f,
                                const std::vector<LirInstr>& ins, int pc) {
        // 【PROMAX-B2】ARITH_GEN(比较子码) + 紧邻 BR 融合。
        if (pc + 1 >= (int)ins.size()) return 0;
        const LirInstr& ai = ins[(size_t)pc];
        if (ai.op != LIR_ARITH_GEN || !(7 <= ai.pred && ai.pred <= 12)) return 0;
        const LirInstr& br = ins[(size_t)(pc + 1)];
        if ((br.op != LIR_BR_IF_NOT && br.op != LIR_BR_IF) || br.a != ai.dst) {
            return 0;
        }
        const int32_t vd = ai.dst;
        if (vd < 0 || (((uint32_t)vd & LIR_GLOBAL_BIT) != 0) || upvalSlotQ(vd)) {
            return 0;
        }
        if (!ana_->cmpFusable(f, pc, vd)) return 0;
        emitBackedgeTick(br, pc + 1);
        const std::string lSlow = lab("fab");
        const bool negate = br.op == LIR_BR_IF_NOT;
        const std::string tgt = fmtQotc(".L%d_%d", fid_, br.target);
        // ---- 快臂：双侧 NUM → 裸 double 比较 ----
        for (int32_t s : {ai.a, ai.b}) {
            if (isRefSlot(s)) {
                addrOf(s, "%r10");
                E("\tcmpb $%d, (%%r10)", VT_NUM);
            } else {
                E("\tcmpb $%d, %s", VT_NUM, slotMem(s).c_str());
            }
            E("\tjne %s", lSlow.c_str());
        }
        loadVPayload(ai.a, "%xmm0");
        loadVPayload(ai.b, "%xmm1");
        fusedBrJcc(ai.pred, negate, tgt);
        // ---- 慢臂：qotrt_arith 原语义 → truthy → 分支 ----
        E("%s:", lSlow.c_str());
        addrOf(ai.a, aG64(1));
        addrOf(ai.b, aG64(2));
        addrOf(vd, aG64(3));
        E("\tmovl $%d, %s", ai.pred, aG32(0));
        ES("\tcall qotrt_arith");
        needUnwindJump(br, pc + 1);
        addrOf(vd, aG64(0));
        ES("\tcall qotrt_truthy_str");
        ES("\ttestq %rax, %rax");
        E("\t%s %s", negate ? "je" : "jne", tgt.c_str());
        return 2;
    }

    // ================================================================ 指令
    void emitInstr(const LirInstr& i, int pc) {
        const FrameLayout& lay = lay_;
        const uint8_t op = i.op;
        const std::string tlab = fmtQotc(".L%d_%d", fid_, i.target);

        if (op == LIR_NOP) return;

        if (op == LIR_GUARD_NUM) {
            for (int32_t s : i.args) {
                cmpTagJmp(s, VT_NUM, tlab);
            }
            return;
        }

        if (op == LIR_GUARD_TYPE) {
            if (i.args.empty()) {
                throw NativeError("GUARD_TYPE 缺少 args（规划/发射口径漂移）");
            }
            cmpTagJmp(i.args[0], i.pred & 0xFF, tlab);
            return;
        }

        if (op == LIR_CONST_F64) {
            const char* r = fRegGet(i.dst);
            if (r != nullptr) {
                // FE4 常量重物化：.rdata 8 字节常量 rip 相对载。
                double d = i.imm;
                std::string bytes;
                bytes.resize(8);
                std::memcpy(&bytes[0], &d, 8);
                std::string lid;
                rdataQ(bytes, 8, &lid);
                E("\tmovsd %s(%%rip), %s", lid.c_str(), r);
                return;
            }
            E("\tmovabsq $%llu, %%rax", (unsigned long long)bitsOfDouble(i.imm));
            ES("\tmovq %rax, %xmm0");
            E("\tmovsd %%xmm0, %s", fMem(i.dst).c_str());
            return;
        }

        if (op == LIR_CONST_VAL) {
            emitConstVal(i);
            return;
        }

        if (op == LIR_MOV_V) {
            copyV(i.a, i.dst);
            return;
        }

        if (op == LIR_MOV_F) {
            const char* ra = fRegGet(i.a);
            const char* rd = fRegGet(i.dst);
            if (ra != nullptr && rd != nullptr) {
                if (std::strcmp(ra, rd) != 0) {
                    E("\tmovsd %s, %s", ra, rd);
                }
                return;
            }
            fLoad(i.a, "%xmm0");
            fStore("%xmm0", i.dst);
            return;
        }

        if (op >= LIR_ADD_F && op <= LIR_POW_F) {
            emitFarith(op, i);
            return;
        }

        if (op == LIR_NEG_F) {
            // 真取负（xorpd 翻符号位）：与 qotrt_unary case 1 逐位一致。
            ES("\tmovabsq $9223372036854775808, %rax");
            ES("\tmovq %rax, %xmm1");
            fLoad(i.a, "%xmm0");
            ES("\txorpd %xmm1, %xmm0");
            fStore("%xmm0", i.dst);
            return;
        }

        if (op == LIR_CMP_F) {
            emitFcmp(i);
            return;
        }

        if (op == LIR_LOAD_F64) {
            // f = (s).t == VT_NUM ? (s).u.d : 0.0（v3 硬化：非 NUM 落 0.0）。
            const int32_t src = i.a;
            const std::string lEnd = lab("ldf");
            const char* dstR = fRegGet(i.dst);
            const char* const tgt = dstR != nullptr ? dstR : "%xmm0";
            ES("\txorl %eax, %eax");
            E("\tmovq %%rax, %s", tgt);
            if (isRefSlot(src)) {
                addrOf(src, "%r10");
                E("\tcmpb $%d, (%%r10)", VT_NUM);
                E("\tjne %s", lEnd.c_str());
                E("\tmovsd 8(%%r10), %s", tgt);
            } else {
                E("\tcmpb $%d, %s", VT_NUM, slotMem(src).c_str());
                E("\tjne %s", lEnd.c_str());
                E("\tmovsd %s, %s", slotMem(src, 8).c_str(), tgt);
            }
            E("%s:", lEnd.c_str());
            return;
        }

        if (op == LIR_STORE_F64) {
            const int32_t dst = i.dst;
            fLoad(i.a, "%xmm0");
            if (isRefSlot(dst)) {
                addrOf(dst, "%r10");
                E("\tmovb $%d, (%%r10)", VT_NUM);
                ES("\tmovsd %xmm0, 8(%r10)");
            } else {
                E("\tmovb $%d, %s", VT_NUM, slotMem(dst).c_str());
                E("\tmovsd %%xmm0, %s", slotMem(dst, 8).c_str());
            }
            return;
        }

        if (op == LIR_ARITH_GEN) {
            // 【可鉴符】typed 整数 ± *：先做与 C++ 裸档/直译器同一条 checked
            // 判定（qotrt_native_checked_arith），溢出即确定性中止。
            const NativeType guardT = typedArithGuard(i);
            if (guardT != NativeType::None) {
                E("\tmovl $%d, %s", (int)guardT, aG32(0));
                E("\tmovl $%d, %s", i.pred, aG32(1));
                addrOf(i.a, aG64(2));
                addrOf(i.b, aG64(3));
                ES("\tcall qotrt_native_checked_arith");
            }
            // qotrt_arith(op, l, r, out)
            addrOf(i.a, aG64(1));
            addrOf(i.b, aG64(2));
            addrOf(i.dst, aG64(3));
            E("\tmovl $%d, %s", i.pred, aG32(0));
            ES("\tcall qotrt_arith");
            return;
        }

        if (op == LIR_UNARY_GEN) {
            // qotrt_unary(op, a, out)
            addrOf(i.a, aG64(1));
            addrOf(i.dst, aG64(2));
            E("\tmovl $%d, %s", i.pred, aG32(0));
            ES("\tcall qotrt_unary");
            return;
        }

        if (op == LIR_BR_IF_NOT || op == LIR_BR_IF) {
            emitBackedgeTick(i, pc);
            needUnwindJump(i, pc);
            addrOf(i.a, aG64(0));
            ES("\tcall qotrt_truthy_str");
            ES("\ttestq %rax, %rax");
            E("\t%s %s", op == LIR_BR_IF_NOT ? "je" : "jne", tlab.c_str());
            return;
        }

        if (op == LIR_BR_F) {
            emitBackedgeTick(i, pc);
            needUnwindJump(i, pc);
            ES("\txorl %eax, %eax");
            ES("\tmovq %rax, %xmm1");
            fLoad(i.a, "%xmm0");
            ES("\tucomisd %xmm1, %xmm0");
            // f == 0.0 → target；NaN：ZF=1 → je 跳
            E("\tje %s", tlab.c_str());
            return;
        }

        if (op == LIR_JMP) {
            needUnwindJump(i, pc);
            if (i.target != pc + 1) {
                emitBackedgeTick(i, pc);
                E("\tjmp %s", tlab.c_str());
            }
            return;
        }

        if (op == LIR_ARENA_PUSH) {
            ES("\tcall qotrt_arena_push");
            return;
        }
        if (op == LIR_ARENA_RESET) {
            ES("\tcall qotrt_arena_pop");
            return;
        }

        if (op == LIR_RET_V) {
            if (curHasTry_) {
                // 先摘着陆点（_restore_landings 占用 rax），再装载返回值
                restoreLandings();
            }
            loadVToRaxRdx(i.a);
            E("\tmovq %d(%%rsp), %%rcx", lay.retp);
            ES("\tmovq %rax, (%rcx)");
            ES("\tmovq %rdx, 8(%rcx)");
            E("\taddq $%d, %%rsp", lay.subAmt);
            ES("\tret");
            return;
        }

        if (op == LIR_RET_F) {
            if (curHasTry_) {
                restoreLandings();
            }
            fLoad(i.a, "%xmm0");
            E("\tmovq %d(%%rsp), %%rcx", lay.retp);
            E("\tmovb $%d, (%%rcx)", VT_NUM);
            ES("\tmovsd %xmm0, 8(%rcx)");
            E("\taddq $%d, %%rsp", lay.subAmt);
            ES("\tret");
            return;
        }

        if (op == LIR_CALL_USER || op == LIR_CALL_BUILTIN) {
            emitCall(i, pc);
            return;
        }

        if (op == LIR_CALL_DYNAMIC) {
            emitCallDynamic(i, pc);
            return;
        }

        if (op == LIR_INDEX_GET) {
            addrOf(i.a, aG64(0));
            addrOf(i.b, aG64(1));
            addrOf(i.dst, aG64(2));
            ES("\tcall qotrt_index_get");
            return;
        }

        if (op == LIR_INDEX_SET) {
            addrOf(i.a, aG64(0));
            addrOf(i.b, aG64(1));
            addrOf(i.c, aG64(2));
            ES("\tcall qotrt_index_set");
            return;
        }

        if (op == LIR_MAKE_ARRAY) {
            const int ret = siteAt(siteRet_, pc);
            E("\tleaq %d(%%rsp), %s", ret, aG64(0));
            E("\tmovl $%d, %s", std::max(4, i.argc), aG32(1));
            ES("\tcall qotrt_arr_new");
            copyVFromSite(ret, i.dst);
            for (int32_t s : i.args) {
                // qotrt_arr_push((QArr*)dst.u.p, &s)
                if (isRefSlot(i.dst)) {
                    addrOf(i.dst, "%r10", /*intoPayload=*/true);
                    E("\tmovq (%r10), %s", aG64(0));
                } else {
                    E("\tmovq %s, %s", slotMem(i.dst, 8).c_str(), aG64(0));
                }
                if (isRefSlot(s)) {
                    addrOf(s, aG64(1));
                } else {
                    E("\tleaq %s, %s", slotMem(s).c_str(), aG64(1));
                }
                ES("\tcall qotrt_arr_push");
            }
            return;
        }

        if (op == LIR_MAKE_DICT) {
            emitMakeDict(i, pc);
            return;
        }

        if (op == LIR_THROW) {
            addrOf(i.a, aG64(0));
            ES("\tcall qotrt_throw");
            return;
        }

        if (op == LIR_TRY_PUSH) {
            emitTryPush(i, pc);
            return;
        }

        if (op == LIR_TRY_POP) {
            if (tryStack_.empty()) {
                throw NativeError("TRY_POP 无配对的 TRY_PUSH");
            }
            const int pushPc = tryStack_.back();
            tryStack_.pop_back();
            const int ld = siteAt(siteLd_, pushPc);
            E("\tmovq %d(%%rsp), %%rax", ld + 64);
            ES("\tmovq %rax, qotrt_landings(%rip)");
            return;
        }

        if (op == LIR_ENV_NEW) {
            emitEnvNew(i);
            return;
        }

        if (op == LIR_MAKE_CLOSURE) {
            const std::string nm =
                (0 <= i.func_idx && i.func_idx < (int)nt_->size())
                    ? (*nt_)[(size_t)i.func_idx]
                    : std::string();
            auto it = cloIndex_.find(nm);
            if (it == cloIndex_.end()) {
                throw NativeError("MAKE_CLOSURE 目标 '" + nm +
                                  "' 不在闭包入口表中");
            }
            const int idx = it->second;
            // qotrt_closure_new(fn, env) sret：&ret, idx, env
            if (i.a >= 0) {
                addrOf(i.a, aG64(2), /*intoPayload=*/true);
                E("\tmovq (%s), %s", aG64(2), aG64(2));
            } else {
                E("\txorl %s, %s", aG32(2), aG32(2));
            }
            E("\tmovl $%d, %s", idx, aG32(1));
            E("\tleaq (%%rsp), %s", aG64(0));
            ES("\tcall qotrt_closure_new");
            ES("\tmovq (%rsp), %rax");
            ES("\tmovq 8(%rsp), %rdx");
            storeVFromRaxRdx(i.dst);
            return;
        }

        if (op == LIR_THROWVAL) {
            // dst = qotrt_thrown（全局 V16）
            ES("\tmovq qotrt_thrown(%rip), %rax");
            ES("\tmovq qotrt_thrown+8(%rip), %rdx");
            storeVFromRaxRdx(i.dst);
            return;
        }

        if (op == LIR_FIELD_GET) {
            emitFieldGet(i);
            return;
        }

        if (op == LIR_FIELD_SET) {
            emitFieldSet(i);
            return;
        }

        if (op == LIR_CALL_OMETHOD) {
            emitOmethod(i, pc);
            return;
        }

        if (op == LIR_STOP) {
            if (curHasTry_) {
                restoreLandings();
            }
            if (isMain_) {
                E("\tjmp .L%d_stop", fid_);
            } else {
                emitRetNull();
                E("\taddq $%d, %%rsp", lay.subAmt);
                ES("\tret");
            }
            return;
        }

        if (op == LIR_REQUIRE || op == LIR_CALL_MODULE) {
            throw NativeError("AOT（native）不支持 require/运行期模块加载");
        }

        throw NativeError(fmtQotc("未知 LIR op %d", (int)op));
    }

    // ---------------------------------------------------------------- 小件
    void copyVFromSite(int site, int32_t dstSlot) {
        E("\tmovq %d(%%rsp), %%rax", site);
        E("\tmovq %d(%%rsp), %%rdx", site + 8);
        storeVFromRaxRdx(dstSlot);
    }

    void emitConstVal(const LirInstr& i) {
        const bool inRange = 0 <= i.a && i.a < (int)consts_.size();
        const LirConstVal* cv = inRange ? &consts_[(size_t)i.a] : nullptr;
        if (cv != nullptr && cv->kind == LirConstVal::Kind::Bool) {
            storeImmV(i.dst, VT_BOOL, bitsOfDouble(cv->b ? 1.0 : 0.0));
            return;
        }
        if (cv != nullptr &&
            (cv->kind == LirConstVal::Kind::Int ||
             cv->kind == LirConstVal::Kind::Float)) {
            // 【S3】整数字面量 → VT_INT（payload 即 i64），与 lir_native 同判据。
            if (cv->kind == LirConstVal::Kind::Int && !cv->big && !numLegacyMode()) {
                storeImmV(i.dst, VT_INT, (uint64_t)cv->i);
                return;
            }
            double d = 0.0;
            if (cv->kind == LirConstVal::Kind::Float) {
                d = cv->f;
            } else if (cv->big) {
                d = std::strtod(cv->bigText.c_str(), nullptr);
            } else {
                d = (double)cv->i;
            }
            storeImmV(i.dst, VT_NUM, bitsOfDouble(d));
            return;
        }
        if (inRange) {
            // 字符串/其它：16B 从常量池拷贝（PROMAX-C1 直读同构）
            ES("\tmovq qotrt_consts(%rip), %r10");
            E("\tmovq %d(%%r10), %%rax", i.a * 16);
            E("\tmovq %d(%%r10), %%rdx", i.a * 16 + 8);
            storeVFromRaxRdx(i.dst);
            return;
        }
        storeImmV(i.dst, VT_NULL, 0);
    }

    void emitFarith(uint8_t op, const LirInstr& i) {
        fLoad(i.a, "%xmm1");
        fLoad(i.b, "%xmm2");
        if (op == LIR_ADD_F) {
            ES("\taddsd %xmm2, %xmm1");
        } else if (op == LIR_SUB_F) {
            ES("\tsubsd %xmm2, %xmm1");
        } else if (op == LIR_MUL_F) {
            ES("\tmulsd %xmm2, %xmm1");
        } else if (op == LIR_DIV_F) {
            // qotrt_fdiv：b != 0 ? a / b : 0.0（NaN b：!=0 为 true → a/b）
            ES("\txorl %eax, %eax");
            ES("\tmovq %rax, %xmm0");
            ES("\tucomisd %xmm0, %xmm2");  // b ? 0
            const std::string lDo = lab("fdiv");
            const std::string lEnd = lab("fdivend");
            E("\tjne %s", lDo.c_str());  // b != 0
            E("\tjp %s", lDo.c_str());   // NaN（unordered）→ 保持 a/b 语义
            ES("\tmovsd %xmm0, %xmm1");  // b == 0 → 0.0
            E("\tjmp %s", lEnd.c_str());
            E("%s:", lDo.c_str());
            ES("\tdivsd %xmm2, %xmm1");
            E("%s:", lEnd.c_str());
        } else if (op == LIR_MOD_F) {
            call2dd("fmod", i);
            return;
        } else if (op == LIR_POW_F) {
            call2dd("pow", i);
            return;
        }
        fStore("%xmm1", i.dst);
    }

    void call2dd(const char* fn, const LirInstr& i) {
        // double fn(double, double)：xmm0=a, xmm1=b → 返回 xmm0。
        fLoad(i.a, "%xmm0");
        fLoad(i.b, "%xmm1");
        E("\tcall %s", fn);
        fStore("%xmm0", i.dst);
    }

    void emitFcmp(const LirInstr& i) {
        // dst = qotrt_bool(fA pred fB)；UCOMISD 标志（SDM），AT&T  反操作数序。
        const int pred = i.pred;
        fLoad(i.a, "%xmm0");
        fLoad(i.b, "%xmm1");
        const std::string lTrue = lab("cmpT");
        const std::string lDone = lab("cmpD");
        if (pred == 7) {  // a > b：dst=a，ja（NaN 排除）
            ES("\tucomisd %xmm1, %xmm0");
            E("\tja %s", lTrue.c_str());
        } else if (pred == 8) {  // a < b：dst=b
            ES("\tucomisd %xmm0, %xmm1");
            E("\tja %s", lTrue.c_str());
        } else if (pred == 9) {  // a >= b：dst=a，jae
            ES("\tucomisd %xmm1, %xmm0");
            E("\tjae %s", lTrue.c_str());
        } else if (pred == 10) {  // a <= b：dst=b
            ES("\tucomisd %xmm0, %xmm1");
            E("\tjae %s", lTrue.c_str());
        } else if (pred == 11) {  // ==：有序且 ZF=1 才真（jp 先排 NaN）
            const std::string lF = lab("cmpF");
            ES("\tucomisd %xmm1, %xmm0");
            E("\tjp %s", lF.c_str());
            E("\tje %s", lTrue.c_str());
            E("%s:", lF.c_str());
        } else {  // != ：NaN（PF=1）→ true
            ES("\tucomisd %xmm1, %xmm0");
            E("\tjp %s", lTrue.c_str());
            E("\tjne %s", lTrue.c_str());
        }
        storeImmV(i.dst, VT_BOOL, bitsOfDouble(0.0));
        E("\tjmp %s", lDone.c_str());
        E("%s:", lTrue.c_str());
        storeImmV(i.dst, VT_BOOL, bitsOfDouble(1.0));
        E("%s:", lDone.c_str());
    }

    void restoreLandings() {
        // while (qotrt_landings != ldbase) qotrt_landings = landings->prev;
        const std::string lLoop = lab("unw");
        const std::string lDone = lab("unwd");
        E("%s:", lLoop.c_str());
        ES("\tmovq qotrt_landings(%rip), %rax");
        E("\tcmpq %d(%%rsp), %%rax", lay_.ldbase);
        E("\tje %s", lDone.c_str());
        ES("\tmovq 64(%rax), %rax");
        ES("\tmovq %rax, qotrt_landings(%rip)");
        E("\tjmp %s", lLoop.c_str());
        E("%s:", lDone.c_str());
    }

    void emitTryPush(const LirInstr& i, int pc) {
        const int ld = siteAt(siteLd_, pc);
        tryStack_.push_back(pc);
        const std::string catchLab = fmtQotc(".L%d_%d", fid_, i.target);
        const std::string lNext = lab("trynext");
        // 着陆点入栈
        E("\tleaq %d(%%rsp), %%rax", ld);
        ES("\tmovq qotrt_landings(%rip), %rcx");
        E("\tmovq %%rcx, %d(%%rsp)", ld + 64);
        ES("\tmovq %rax, qotrt_landings(%rip)");
        // qhit = qot_sjmp(&ld)
        E("\tleaq %d(%%rsp), %s", ld, aG64(0));
        ES("\tcall qot_sjmp");
        // 恢复路径（eax≠0）：卸链 + 进 catch；直挂路径（eax==0）：顺行
        ES("\ttestl %eax, %eax");
        E("\tje %s", lNext.c_str());
        E("\tmovq %d(%%rsp), %%rax", ld + 64);
        ES("\tmovq %rax, qotrt_landings(%rip)");
        E("\tjmp %s", catchLab.c_str());
        E("%s:", lNext.c_str());
    }

    void emitEnvNew(const LirInstr& i) {
        const int nCaps = i.a;
        // parent = envp（第 5 参传入的词法父环境；cgen 同律：envp if has_env else 0）
        if (nCaps == 0) {
            // qotrt_env_link0(parent)：单参
            if (curHasEnv_) {
                E("\tmovq %d(%%rsp), %s", lay_.envp, aG64(0));
            } else {
                E("\txorl %s, %s", aG32(0), aG32(0));
            }
            ES("\tcall qotrt_env_link0");
        } else {
            // qotrt_env_new(n, parent)
            if (curHasEnv_) {
                E("\tmovq %d(%%rsp), %s", lay_.envp, aG64(1));
            } else {
                E("\txorl %s, %s", aG32(1), aG32(1));
            }
            E("\tmovl $%d, %s", nCaps, aG32(0));
            ES("\tcall qotrt_env_new");
        }
        ES("\tmovq %rax, %rdx");
        // env0 必须先写（rax 新鲜；ref 槽寻址路径会毁 rax）—— P-F1 同构
        if (curHasEnv_) {
            E("\tmovq %%rax, %d(%%rsp)", lay_.env0);
        }
        // tag=VT_ENV 写 dst（rdx=payload）
        if (isRefSlot(i.dst)) {
            addrOf(i.dst, "%r11");
            E("\tmovb $%d, (%%r11)", VT_ENV);
            ES("\tmovq %%rdx, 8(%r11)");
            return;
        }
        E("\tmovb $%d, %s", VT_ENV, slotMem(i.dst).c_str());
        E("\tmovq %%rdx, %s", slotMem(i.dst, 8).c_str());
    }

    void fillArgsSite(const std::vector<int32_t>& args, int argsSite) {
        for (size_t k = 0; k < args.size(); k++) {
            const int32_t s = args[k];
            if (isRefSlot(s)) {
                addrOf(s, "%r10");
                ES("\tmovq (%r10), %rax");
                ES("\tmovq 8(%r10), %rdx");
            } else {
                E("\tmovq %s, %%rax", slotMem(s).c_str());
                E("\tmovq %s, %%rdx", slotMem(s, 8).c_str());
            }
            E("\tmovq %%rax, %d(%%rsp)", argsSite + (int)k * 16);
            E("\tmovq %%rdx, %d(%%rsp)", argsSite + (int)k * 16 + 8);
        }
    }

    void emitDepthPlus1() {
        // depth+1 落进「第 4 整参」寄存器（Win64 r9d / SysV ecx）。
        if (isMain_) {
            E("\tmovl $1, %s", aG32(3));
        } else {
            E("\tmovl %d(%%rsp), %s", lay_.depth, aG32(3));
            E("\taddl $1, %s", aG32(3));
        }
    }

    // ---------------------------------------------------------- v3 f 组窗口
    void windowDefsReachOutside(
        const LirFunction& f, const std::vector<LirInstr>& ins,
        const std::vector<int>& winPcs,
        const std::map<int32_t, std::vector<int>>& winDefs, bool* rejected) {
        const auto t0 = std::chrono::steady_clock::now();
        windowDefsReachOutsideImpl(f, ins, winPcs, winDefs, rejected);
        tWin_ += std::chrono::duration<double, std::milli>(
                     std::chrono::steady_clock::now() - t0)
                     .count();
    }

    void windowDefsReachOutsideImpl(
        const LirFunction& f, const std::vector<LirInstr>& ins,
        const std::vector<int>& winPcs,
        const std::map<int32_t, std::vector<int>>& winDefs, bool* rejected) {
        *rejected = false;
        std::vector<int32_t> slots;
        for (const auto& kv : winDefs) {
            if (!kv.second.empty()) slots.push_back(kv.first);
        }
        if (slots.empty()) return;
        const std::set<int> win(winPcs.begin(), winPcs.end());
        // slot → 窗口外读取点
        std::map<int32_t, std::vector<int>> readers;
        bool anyReader = false;
        for (int32_t s : slots) {
            auto it = fReaders_.find(s);
            if (it == fReaders_.end()) continue;
            for (int u : it->second) {
                if (win.count(u) == 0) readers[s].push_back(u);
            }
            if (!readers[s].empty()) anyReader = true;
        }
        if (!anyReader) return;
        // IN/OUT 与窗口无关（gen = 全函数最后 def）→ 按槽记忆化（P5 性能）。
        FlowCtx& ctx = flowCtxOf(f);
        for (int32_t slot : slots) {
            auto rit = readers.find(slot);
            if (rit == readers.end()) continue;
            const WinFlow& wf = slotFlowOf(ctx, f, slot);
            const std::vector<int>& dpcs = winDefs.at(slot);
            for (int upc : rit->second) {
                const int b = ctx.bidOf[(size_t)upc];
                const int st = ctx.blocks[(size_t)b].first;
                // reach = IN[b] 再块内前扫覆盖（{p} 单元素特判免拷贝）。
                const std::vector<int32_t>& inB = wf.inS[(size_t)b];
                int single = -1;
                bool singleMode = false;
                for (int p = st; p < upc; p++) {
                    if (slotDefsHere(ins[(size_t)p], slot)) {
                        single = p;
                        singleMode = true;
                    }
                }
                bool hit = false;
                if (singleMode) {
                    for (int x : dpcs) hit = hit || x == single;
                } else {
                    for (int x : dpcs) {
                        hit = hit ||
                              std::binary_search(inB.begin(), inB.end(), x);
                    }
                }
                if (hit) {
                    *rejected = true;
                    return;
                }
            }
        }
    }

    bool emitFGroupOperand(const LirInstr& x, const char* xmm) {
        // 组头操作数 → xmm（LOAD_F64 带 0.0 确定性硬化）。False = 非组头形态。
        const uint8_t op = x.op;
        if (op == LIR_LOAD_F64) {
            const int32_t src = x.a;
            const std::string lInt = lab("gint");
            const std::string lEnd = lab("gend");
            ES("\txorl %eax, %eax");
            E("\tmovq %%rax, %s", xmm);  // 预置 0.0
            // 数值判定 = qotrt_is_num_tag 口径：VT_NUM 直载 double；
            // VT_INT（S3 i64）必须 cvtsi2sd 转换（p22 实证：2^63 比较，
            // 把 INT payload 当 tag≠NUM 归 0.0 会把真值比较成假）。
            if (isRefSlot(src)) {
                addrOf(src, "%r10");
                E("\tcmpb $%d, (%%r10)", VT_NUM);
                E("\tje %s", lInt.c_str());
                E("\tcmpb $%d, (%%r10)", VT_INT);
                E("\tjne %s", lEnd.c_str());
                E("\tcvtsi2sdq 8(%r10), %s", xmm);
                E("\tjmp %s", lEnd.c_str());
                E("%s:", lInt.c_str());
                ES(std::string("\tmovsd 8(%r10), ") + xmm);
            } else {
                E("\tcmpb $%d, %s", VT_NUM, slotMem(src).c_str());
                E("\tje %s", lInt.c_str());
                E("\tcmpb $%d, %s", VT_INT, slotMem(src).c_str());
                E("\tjne %s", lEnd.c_str());
                E("\tcvtsi2sdq %s, %s", slotMem(src, 8).c_str(), xmm);
                E("\tjmp %s", lEnd.c_str());
                E("%s:", lInt.c_str());
                E("\tmovsd %s, %s", slotMem(src, 8).c_str(), xmm);
            }
            E("%s:", lEnd.c_str());
            return true;
        }
        if (op == LIR_MOV_F) {
            fLoad(x.a, xmm);
            return true;
        }
        if (op == LIR_CONST_F64) {
            E("\tmovabsq $%llu, %%rax", (unsigned long long)bitsOfDouble(x.imm));
            E("\tmovq %%rax, %s", xmm);
            return true;
        }
        return false;
    }

    int tryEmitF64Group(const LirFunction& f, const std::vector<LirInstr>& ins,
                        int pc) {
        // f 组窗口融合（v3）：[X1,X2,OP_F,STORE](4) / [X1,X2,CMP_F](3) /
        // [X1,NEG_F,STORE](3)。
        if (envIsOne("QOT_NO_FGROUP")) return 0;
        const int n = (int)ins.size();
        if (pc + 2 >= n) return 0;
        const LirInstr& x1 = ins[(size_t)pc];
        const LirInstr& x2 = ins[(size_t)(pc + 1)];
        const bool x1ok = x1.op == LIR_LOAD_F64 || x1.op == LIR_MOV_F ||
                          x1.op == LIR_CONST_F64;
        const bool x2ok = x2.op == LIR_LOAD_F64 || x2.op == LIR_MOV_F ||
                          x2.op == LIR_CONST_F64;
        if (!x1ok || !x2ok) return 0;
        const LirInstr& head = ins[(size_t)(pc + 2)];
        const uint8_t op = head.op;

        if (op >= LIR_ADD_F && op <= LIR_POW_F && pc + 3 < n &&
            ins[(size_t)(pc + 3)].op == LIR_STORE_F64 && x1.dst == head.a &&
            x2.dst == head.b && ins[(size_t)(pc + 3)].a == head.dst) {
            // Python dict 字面量「后键覆盖前键」语义（槽重合时保留后者）。
            std::map<int32_t, std::vector<int>> winDefs;
            winDefs[head.a] = {pc};
            winDefs[head.b] = {pc + 1};
            winDefs[head.dst] = {pc + 2};
            bool rejected = false;
            windowDefsReachOutside(f, ins, {pc, pc + 1, pc + 2, pc + 3}, winDefs,
                                   &rejected);
            if (rejected) return 0;
            // MOD/POW → double fn(double, double) ABI：(xmm0, xmm1)，结果 xmm0。
            if (op == LIR_MOD_F || op == LIR_POW_F) {
                emitFGroupOperand(x1, "%xmm0");
                emitFGroupOperand(x2, "%xmm1");
                E("\tcall %s", op == LIR_MOD_F ? "fmod" : "pow");
                emitVStoreNum(ins[(size_t)(pc + 3)].dst, "%xmm0");
            } else {
                emitFGroupOperand(x1, "%xmm1");
                emitFGroupOperand(x2, "%xmm2");
                if (op == LIR_ADD_F) {
                    ES("\taddsd %xmm2, %xmm1");
                } else if (op == LIR_SUB_F) {
                    ES("\tsubsd %xmm2, %xmm1");
                } else if (op == LIR_MUL_F) {
                    ES("\tmulsd %xmm2, %xmm1");
                } else {
                    // qotrt_fdiv 口径：b != 0 ? a/b : 0.0（NaN b 走 a/b）
                    ES("\txorl %eax, %eax");
                    ES("\tmovq %rax, %xmm0");
                    ES("\tucomisd %xmm0, %xmm2");
                    const std::string lDo = lab("gfdiv");
                    const std::string lEnd2 = lab("gfdivend");
                    E("\tjne %s", lDo.c_str());
                    E("\tjp %s", lDo.c_str());
                    ES("\tmovsd %xmm0, %xmm1");
                    E("\tjmp %s", lEnd2.c_str());
                    E("%s:", lDo.c_str());
                    ES("\tdivsd %xmm2, %xmm1");
                    E("%s:", lEnd2.c_str());
                }
                emitVStoreNum(ins[(size_t)(pc + 3)].dst, "%xmm1");
            }
            return 4;
        }

        if (op == LIR_CMP_F && x1.dst == head.a && x2.dst == head.b) {
            std::map<int32_t, std::vector<int>> winDefs;
            winDefs[x1.dst] = {pc};
            winDefs[x2.dst] = {pc + 1};
            bool rejected = false;
            windowDefsReachOutside(f, ins, {pc, pc + 1, pc + 2}, winDefs,
                                   &rejected);
            if (rejected) return 0;
            emitFGroupOperand(x1, "%xmm0");
            emitFGroupOperand(x2, "%xmm1");
            storeCmpBool(head.pred, head.dst);
            return 3;
        }

        if (op == LIR_NEG_F && pc + 2 < n &&
            ins[(size_t)(pc + 2)].op == LIR_STORE_F64 && x1.dst == head.a &&
            ins[(size_t)(pc + 2)].a == head.dst) {
            std::map<int32_t, std::vector<int>> winDefs;
            winDefs[x1.dst] = {pc};
            winDefs[head.dst] = {pc + 1};
            bool rejected = false;
            windowDefsReachOutside(f, ins, {pc, pc + 1, pc + 2}, winDefs,
                                   &rejected);
            if (rejected) return 0;
            emitFGroupOperand(x1, "%xmm0");
            ES("\tmovabsq $9223372036854775808, %rax");
            ES("\tmovq %rax, %xmm1");
            ES("\txorpd %xmm1, %xmm0");
            emitVStoreNum(ins[(size_t)(pc + 2)].dst, "%xmm0");
            return 3;
        }
        return 0;
    }

    void emitVStoreNum(int32_t dst, const char* res) {
        // V 槽直落 NUM：tag=VT_NUM + payload=res（ref 槽走 r10）。
        if (isRefSlot(dst)) {
            addrOf(dst, "%r10");
            E("\tmovb $%d, (%%r10)", VT_NUM);
            ES(std::string("\tmovsd ") + res + ", 8(%r10)");
        } else {
            E("\tmovb $%d, %s", VT_NUM, slotMem(dst).c_str());
            ES(std::string("\tmovsd ") + res + ", " + slotMem(dst, 8));
        }
    }

    void storeCmpBool(int pred, int32_t dst) {
        // xmm0=a, xmm1=b 已就位 → bool V 直写（_emit_fcmp 的极性/NaN 口径）。
        const std::string lTrue = lab("gcmpT");
        const std::string lDone = lab("gcmpD");
        if (pred == 7) {
            ES("\tucomisd %xmm1, %xmm0");
            E("\tja %s", lTrue.c_str());
        } else if (pred == 8) {
            ES("\tucomisd %xmm0, %xmm1");
            E("\tja %s", lTrue.c_str());
        } else if (pred == 9) {
            ES("\tucomisd %xmm1, %xmm0");
            E("\tjae %s", lTrue.c_str());
        } else if (pred == 10) {
            ES("\tucomisd %xmm0, %xmm1");
            E("\tjae %s", lTrue.c_str());
        } else if (pred == 11) {
            const std::string lF = lab("gcmpF");
            ES("\tucomisd %xmm1, %xmm0");
            E("\tjp %s", lF.c_str());
            E("\tje %s", lTrue.c_str());
            E("%s:", lF.c_str());
        } else {
            ES("\tucomisd %xmm1, %xmm0");
            E("\tjp %s", lTrue.c_str());
            E("\tjne %s", lTrue.c_str());
        }
        storeImmV(dst, VT_BOOL, bitsOfDouble(0.0));
        E("\tjmp %s", lDone.c_str());
        E("%s:", lTrue.c_str());
        storeImmV(dst, VT_BOOL, bitsOfDouble(1.0));
        E("%s:", lDone.c_str());
    }

    void emitCall(const LirInstr& i, int pc) {
        // CALL_USER / CALL_BUILTIN 通用形态（语义单一来源 = argc 入口）。
        const int argsSite = siteAt(siteArgs_, pc);
        const int ret = siteAt(siteRet_, pc);
        const LirFunction* calleeF = nullptr;
        std::string nm;
        if (i.op == LIR_CALL_BUILTIN) {
            nm = (0 <= i.name_idx && i.name_idx < (int)nt_->size())
                     ? (*nt_)[(size_t)i.name_idx]
                     : std::string();
            const char* suffix = aotBuiltinSymbol(nm);
            if (suffix == nullptr) {
                const std::vector<std::string> eng = engineOfBuiltin(nm);
                if (!eng.empty()) {
                    std::string joined;
                    for (size_t k = 0; k < eng.size(); k++) {
                        if (k) joined += "/";
                        joined += eng[k];
                    }
                    throw NativeError(
                        fmtQotc("内置函数 %s() 属于 [%s] 引擎，AOT（native）不支"
                                "持：该调用无法编译。请在 builtins.toml 里为它补"
                                "上 native 引擎与 qotrt 符号，或改用 AOT 支持的"
                                "写法。",
                                nm.c_str(), joined.c_str()));
                }
                throw NativeError("未知内置函数 " + nm +
                                  "：builtins.toml 未登记该名字");
            }
            calleeSym_ = std::string("qotrt_") + suffix;
        } else {
            nm = (0 <= i.func_idx && i.func_idx < (int)nt_->size())
                     ? (*nt_)[(size_t)i.func_idx]
                     : std::string();
            auto it = fnByName_.find(nm);
            if (it == fnByName_.end()) {
                throw NativeError(
                    fmtQotc("CALL_USER 目标解析失败 idx=%d", i.func_idx));
            }
            calleeF = it->second;
            calleeSym_ = "qot_u_" + cSanitizeName(nm);
        }
        // 【可鉴符】typed 整数 int_div/int_mod：除零确定性中止（三档一致）。
        if (i.op == LIR_CALL_BUILTIN && typedDivGuard(i, nm)) {
            std::string opLab;
            rdataQ(nm + std::string(1, '\0'), 1, &opLab);
            addrOf(i.args[0], aG64(0));
            addrOf(i.args[1], aG64(1));
            E("\tleaq %s(%%rip), %s", opLab.c_str(), aG64(2));
            ES("\tcall qotrt_native_checked_divzero");
        }
        std::string fastDone;
        if (i.op == LIR_CALL_USER && fast_ != nullptr) {
            fastDone = tryFastCallHead(i);
        }
        fillArgsSite(i.args, argsSite);
        const auto coreIt =
            (i.op == LIR_CALL_BUILTIN && i.argc == 1 && (int)i.args.size() == 1)
                ? builtinCore1().find(nm)
                : builtinCore1().end();
        if (coreIt != builtinCore1().end()) {
            // N-05 单参快通道（cpp 后端同款）：直连核心入口。sret 形态：
            // &ret, &arg。
            addrOf(i.args[0], aG64(1));
            E("\tleaq %d(%%rsp), %s", ret, aG64(0));
            E("\tcall %s", coreIt->second.c_str());
            copyVFromSite(ret, i.dst);
            return;
        }
        if (i.op == LIR_CALL_BUILTIN && calleeSym_ == "qotrt_output") {
            // void qotrt_output(V16 *args, int argc)；dst = null
            E("\tleaq %d(%%rsp), %s", argsSite, aG64(0));
            E("\tmovl $%d, %s", i.argc, aG32(1));
            ES("\tcall qotrt_output");
            storeImmV(i.dst, VT_NULL, 0);
            return;
        }
        if (i.op == LIR_CALL_USER) {
            emitDepthPlus1();
            if (nativeHasEnv(*calleeF)) {
                if (curHasEnv_) {
                    E("\tmovq %d(%%rsp), %%rax", lay_.env0);
                } else {
                    ES("\txorl %eax, %eax");
                }
                if constexpr (kSysV) {
                    E("\tmovq %%rax, %s", aG64(4));  // SysV：第 5 参 = r8
                } else {
                    ES("\tmovq %rax, 32(%rsp)");
                }
            } else if constexpr (kSysV) {
                ES("\txorl %r8d, %r8d");
            } else {
                ES("\tmovq $0, 32(%rsp)");
            }
        }
        E("\tleaq %d(%%rsp), %s", argsSite, aG64(1));
        E("\tmovl $%d, %s", i.argc, aG32(2));
        E("\tleaq %d(%%rsp), %s", ret, aG64(0));
        E("\tcall %s", calleeSym_.c_str());
        copyVFromSite(ret, i.dst);
        if (!fastDone.empty()) {
            E("%s:", fastDone.c_str());
        }
    }

    // ---------------------------------------------------------- v2 N-04 快臂
    std::string tryFastCallHead(const LirInstr& i) {
        // N-04 调用点快臂（cpp 同款 guard 全真形态）。返回 done 标签；不资格
        // 返回空串。
        const std::string nm =
            (0 <= i.func_idx && i.func_idx < (int)nt_->size())
                ? (*nt_)[(size_t)i.func_idx]
                : std::string();
        std::pair<std::string, int> key;
        if (nm.empty() || !fast_->fastKey(nm, i.argc, &key)) return "";
        if ((int)i.args.size() != i.argc || i.argc > 8) return "";
        const std::string lSlow = lab("fs");
        const std::string lDone = lab("fd");
        for (int32_t s : i.args) {
            if (isRefSlot(s)) {
                addrOf(s, "%r10");
                E("\tcmpb $%d, (%%r10)", VT_NUM);
            } else {
                E("\tcmpb $%d, %s", VT_NUM, slotMem(s).c_str());
            }
            E("\tjne %s", lSlow.c_str());
        }
        for (int k = 0; k < (int)i.args.size(); k++) {
            loadVPayload(i.args[(size_t)k],
                         fmtQotc("%%xmm%d", k).c_str());
        }
        // depth+1 → r10d
        if (isMain_) {
            ES("\tmovl $1, %r10d");
        } else {
            E("\tmovl %d(%%rsp), %%r10d", lay_.depth);
            ES("\taddl $1, %r10d");
        }
        E("\tcall %s", fast_->symbol(nm, i.argc).c_str());
        // dst = qotrt_num(xmm0)：tag=VT_NUM + payload 直落
        if (isRefSlot(i.dst)) {
            addrOf(i.dst, "%rax");
            E("\tmovb $%d, (%%rax)", VT_NUM);
            ES("\tmovsd %xmm0, 8(%rax)");
        } else {
            E("\tmovb $%d, %s", VT_NUM, slotMem(i.dst).c_str());
            E("\tmovsd %%xmm0, %s", slotMem(i.dst, 8).c_str());
        }
        E("\tjmp %s", lDone.c_str());
        E("%s:", lSlow.c_str());
        return lDone;
    }

    void emitFastFuncs() {
        if (fast_ == nullptr) return;
        for (const auto& kv : fast_->forms) {
            emitFastFunc(kv.first.first, kv.first.second);
        }
    }

    static int frame8(int raw) {
        // 帧尺寸：≥ raw 且 ≡ 8 (mod 16)（call 前 rsp%16==0 纪律）。
        int n = (raw + 15) & ~15;
        if (n % 16 == 0) n += 8;
        return n;
    }

    void emitFastFunc(const std::string& name, int argc) {
        const FastPlanInfo& info = fast_->forms.at(std::make_pair(name, argc));
        const Func2& f2 = info.f2;
        const LirFunction* snap = fast_->snapOf(name);
        const std::vector<std::string>& nt =
            snap != nullptr ? snap->name_table : emptyStrs_;
        const int nq = snap != nullptr ? snap->n_slots_v : 0;
        const int dep = nq * 8;
        const int frame = frame8(dep + 8);
        const int fid = 0x40000000 + nfast_;
        nfast_ += 1;
        const std::string sym = fast_->symbol(name, argc);
        const auto q = [](int s) { return fmtQotc("%d(%%rsp)", s * 8); };

        ES("");
        ES("\t.align 16");
        if constexpr (kSysV) {
            E("\t.type %s, @function", sym.c_str());
        } else {
            E("\t.def %s; .scl 2; .type 32; .endef", sym.c_str());
        }
        E("%s:", sym.c_str());
        if constexpr (!kSysV) {
            E("\t.seh_proc %s", sym.c_str());
            E("\tsubq $%d, %%rsp", frame);
            E("\t.seh_stackalloc %d", frame);
            ES("\t.seh_endprologue");
        } else {
            E("\tsubq $%d, %%rsp", frame);
        }
        E("\tmovl %%r10d, %d(%%rsp)", dep);
        // 深度护栏（cpp 同款）：qotrt_max_depth 是 int —— 必须 cmpl 32 位比较。
        const std::string lOk = lab("fdep");
        ES("\tcmpl qotrt_max_depth(%rip), %r10d");
        E("\tjle %s", lOk.c_str());
        E("\tmovl %r10d, %s", aG32(0));
        ES("\tcall qotrt_fail_depth");
        E("%s:", lOk.c_str());
        // q 槽清零 + 形参绑定（cpp：double q=0.0; q_k=p_k —— 防御性一致）
        ES("\txorl %eax, %eax");
        for (int s = 0; s < nq; s++) {
            E("\tmovq %%rax, %s", q(s).c_str());
        }
        for (int k = 0; k < info.nbind; k++) {
            E("\tmovsd %%xmm%d, %s", k, q(k).c_str());
        }
        const std::string lEp = lab("fep");
        for (const Block& b : f2.blocks) {
            E(".L%d_%d:", fid, b.id);
            for (const LirInstr& ins : info.bAll[(size_t)b.id]) {
                emitFastInstr(ins, q, dep, fid, lEp, nt, argc);
            }
        }
        E("%s:", lEp.c_str());
        E("\taddq $%d, %%rsp", frame);
        ES("\tret");
        if constexpr (!kSysV) {
            ES("\t.seh_endproc");
        }
    }

    void emitFastInstr(const LirInstr& i, const std::function<std::string(int)>& q,
                       int dep, int fid, const std::string& lEp,
                       const std::vector<std::string>& nt, int argc) {
        // 快体单指令发射（op 面 = FastPlanner 资格集；超出即编译期报错）。
        const uint8_t op = i.op;
        if (op == LIR_CONST_VAL) {
            const LirConstVal* cv = nullptr;
            if (0 <= i.a && i.a < (int)consts_.size()) cv = &consts_[(size_t)i.a];
            if (cv != nullptr && cv->kind == LirConstVal::Kind::Bool) {
                E("\tmovabsq $%llu, %%rax",
                  (unsigned long long)bitsOfDouble(cv->b ? 1.0 : 0.0));
                E("\tmovq %%rax, %s", q(i.dst).c_str());
            } else if (cv != nullptr && (cv->kind == LirConstVal::Kind::Int ||
                                         cv->kind == LirConstVal::Kind::Float)) {
                double d = 0.0;
                if (cv->kind == LirConstVal::Kind::Float) {
                    d = cv->f;
                } else if (cv->big) {
                    d = std::strtod(cv->bigText.c_str(), nullptr);
                } else {
                    d = (double)cv->i;
                }
                E("\tmovabsq $%llu, %%rax", (unsigned long long)bitsOfDouble(d));
                E("\tmovq %%rax, %s", q(i.dst).c_str());
            }
            // None 形态 = 死定义（分析已保证无人读取）→ 不发射
            return;
        }
        if (op == LIR_MOV_V) {
            E("\tmovsd %s, %%xmm0", q(i.a).c_str());
            E("\tmovsd %%xmm0, %s", q(i.dst).c_str());
            return;
        }
        if (op == LIR_UNARY_GEN) {
            // 真取负（-0.0 口径与 qotrt_unary case 1 逐位一致）
            ES("\tmovabsq $9223372036854775808, %rax");
            ES("\tmovq %rax, %xmm1");
            E("\tmovsd %s, %%xmm0", q(i.a).c_str());
            ES("\txorpd %xmm1, %xmm0");
            E("\tmovsd %%xmm0, %s", q(i.dst).c_str());
            return;
        }
        if (op == LIR_ARITH_GEN) {
            const int pred = i.pred;
            if (pred == 1 || pred == 2 || pred == 3) {
                E("\tmovsd %s, %%xmm1", q(i.a).c_str());
                E("\tmovsd %s, %%xmm2", q(i.b).c_str());
                if (pred == 1) {
                    ES("\taddsd %xmm2, %xmm1");
                } else if (pred == 2) {
                    ES("\tsubsd %xmm2, %xmm1");
                } else {
                    ES("\tmulsd %xmm2, %xmm1");
                }
                E("\tmovsd %%xmm1, %s", q(i.dst).c_str());
                return;
            }
            if (pred == 4) {
                // qotrt_fdiv 口径：b != 0 ? a/b : 0.0（NaN b 走 a/b）
                E("\tmovsd %s, %%xmm1", q(i.a).c_str());
                E("\tmovsd %s, %%xmm2", q(i.b).c_str());
                ES("\txorl %eax, %eax");
                ES("\tmovq %rax, %xmm0");
                ES("\tucomisd %xmm0, %xmm2");
                const std::string lDo = lab("qfdiv");
                const std::string lEnd = lab("qfdivend");
                E("\tjne %s", lDo.c_str());
                E("\tjp %s", lDo.c_str());
                ES("\tmovsd %xmm0, %xmm1");
                E("\tjmp %s", lEnd.c_str());
                E("%s:", lDo.c_str());
                ES("\tdivsd %xmm2, %xmm1");
                E("%s:", lEnd.c_str());
                E("\tmovsd %%xmm1, %s", q(i.dst).c_str());
                return;
            }
            if (pred == 5) {
                E("\tmovsd %s, %%xmm0", q(i.a).c_str());
                E("\tmovsd %s, %%xmm1", q(i.b).c_str());
                ES("\tcall fmod");
                E("\tmovsd %%xmm0, %s", q(i.dst).c_str());
                return;
            }
            if (pred == 6) {
                E("\tmovsd %s, %%xmm0", q(i.a).c_str());
                E("\tmovsd %s, %%xmm1", q(i.b).c_str());
                ES("\tcall pow");
                E("\tmovsd %%xmm0, %s", q(i.dst).c_str());
                return;
            }
            // 7..12：比较 → 0.0/1.0（与 _emit_fcmp 同一 jcc 极性表）
            E("\tmovsd %s, %%xmm0", q(i.a).c_str());
            E("\tmovsd %s, %%xmm1", q(i.b).c_str());
            const std::string lTrue = lab("qcmpT");
            const std::string lDone = lab("qcmpD");
            if (pred == 7) {
                ES("\tucomisd %xmm1, %xmm0");
                E("\tja %s", lTrue.c_str());
            } else if (pred == 8) {
                ES("\tucomisd %xmm0, %xmm1");
                E("\tja %s", lTrue.c_str());
            } else if (pred == 9) {
                ES("\tucomisd %xmm1, %xmm0");
                E("\tjae %s", lTrue.c_str());
            } else if (pred == 10) {
                ES("\tucomisd %xmm0, %xmm1");
                E("\tjae %s", lTrue.c_str());
            } else if (pred == 11) {
                const std::string lF = lab("qcmpF");
                ES("\tucomisd %xmm1, %xmm0");
                E("\tjp %s", lF.c_str());
                E("\tje %s", lTrue.c_str());
                E("%s:", lF.c_str());
            } else {
                ES("\tucomisd %xmm1, %xmm0");
                E("\tjp %s", lTrue.c_str());
                E("\tjne %s", lTrue.c_str());
            }
            ES("\txorl %eax, %eax");
            E("\tmovq %%rax, %s", q(i.dst).c_str());
            E("\tjmp %s", lDone.c_str());
            E("%s:", lTrue.c_str());
            E("\tmovabsq $%llu, %%rax", (unsigned long long)bitsOfDouble(1.0));
            E("\tmovq %%rax, %s", q(i.dst).c_str());
            E("%s:", lDone.c_str());
            return;
        }
        if (op == LIR_BR_IF_NOT || op == LIR_BR_IF) {
            // 快体真值 = q != 0.0（bool 槽 1.0/0.0 的数值口径，cpp 同款）
            E("\tmovsd %s, %%xmm0", q(i.a).c_str());
            ES("\txorl %eax, %eax");
            ES("\tmovq %rax, %xmm1");
            ES("\tucomisd %xmm1, %xmm0");
            const std::string tgt = fmtQotc(".L%d_%d", fid, i.target);
            if (op == LIR_BR_IF) {
                E("\tjp %s", tgt.c_str());  // NaN != 0 为真
                E("\tjne %s", tgt.c_str());
            } else {
                const std::string lCont = lab("qbn");
                E("\tjp %s", lCont.c_str());
                E("\tje %s", tgt.c_str());
                E("%s:", lCont.c_str());
            }
            return;
        }
        if (op == LIR_JMP) {
            E("\tjmp .L%d_%d", fid, i.target);
            return;
        }
        if (op == LIR_RET_V) {
            E("\tmovsd %s, %%xmm0", q(i.a).c_str());
            E("\tjmp %s", lEp.c_str());
            return;
        }
        if (op == LIR_CALL_USER) {
            const std::string nm2 =
                (0 <= i.func_idx && i.func_idx < (int)nt.size())
                    ? nt[(size_t)i.func_idx]
                    : std::string();
            std::pair<std::string, int> key;
            if (nm2.empty() || !fast_->fastKey(nm2, i.argc, &key)) {
                throw NativeError(fmtQotc("N-04: 快体内出现无快入口的调用 '%s'",
                                          nm2.c_str()));
            }
            if ((int)i.args.size() != i.argc || i.argc > 8) {
                throw NativeError(fmtQotc("N-04: 快体内调用实参数异常 '%s'",
                                          nm2.c_str()));
            }
            for (int k = 0; k < (int)i.args.size(); k++) {
                E("\tmovsd %s, %%xmm%d", q(i.args[(size_t)k]).c_str(), k);
            }
            E("\tmovl %d(%%rsp), %%r10d", dep);
            ES("\taddl $1, %r10d");
            E("\tcall %s", fast_->symbol(nm2, i.argc).c_str());
            E("\tmovsd %%xmm0, %s", q(i.dst).c_str());
            return;
        }
        (void)argc;
        throw NativeError(fmtQotc("N-04: 快体内出现不支持的指令 op=%d", (int)op));
    }

    void emitCallDynamic(const LirInstr& i, int pc) {
        const int argsSite = siteAt(siteArgs_, pc);
        const int ret = siteAt(siteRet_, pc);
        const int ntab = std::max(1, (int)nt_->size());
        const int32_t cloSlot = i.a;
        fillArgsSite(i.args, argsSite);
        const std::string lFailTag = lab("clofailT");  // 非闭包 → fail(tag)
        const std::string lFailBnd = lab("clofailB");  // 边界 → fail(VT_CLOSURE)
        const std::string lDone = lab("clodone");
        if (isRefSlot(cloSlot)) {
            addrOf(cloSlot, "%r10");
            E("\tcmpb $%d, (%%r10)", VT_CLOSURE);
            E("\tjne %s", lFailTag.c_str());
            ES("\tmovq 8(%r10), %rax");  // QClosure*
        } else {
            E("\tcmpb $%d, %s", VT_CLOSURE, slotMem(cloSlot).c_str());
            E("\tjne %s", lFailTag.c_str());
            E("\tmovq %s, %%rax", slotMem(cloSlot, 8).c_str());
        }
        // 0 <= c->fn < ntab（边界 → fail(VT_CLOSURE)）
        ES("\tmovq 8(%rax), %r11");
        if constexpr (kSysV) {
            E("\tmovq %%r11, %s", aG64(4));  // env = 第 5 参（r8）
        } else {
            ES("\tmovq %r11, 32(%rsp)");
        }
        ES("\tmovslq (%rax), %rax");
        ES("\ttestl %eax, %eax");
        E("\tjs %s", lFailBnd.c_str());
        E("\tcmpl $%d, %%eax", ntab);
        E("\tjge %s", lFailBnd.c_str());
        // 装配：&ret, args, argc, depth+1, c->env
        emitDepthPlus1();
        E("\tleaq %d(%%rsp), %s", argsSite, aG64(1));
        E("\tmovl $%d, %s", i.argc, aG32(2));
        E("\tleaq %d(%%rsp), %s", ret, aG64(0));
        ES("\tleaq qot_clo_fns(%rip), %r10");
        ES("\tcall *(%r10,%rax,8)");
        copyVFromSite(ret, i.dst);
        E("\tjmp %s", lDone.c_str());
        E("%s:", lFailBnd.c_str());
        E("\tmovl $%d, %s", VT_CLOSURE, aG32(0));
        ES("\tcall qotrt_fail_not_callable");
        E("%s:", lFailTag.c_str());
        if (isRefSlot(cloSlot)) {
            addrOf(cloSlot, "%r10");
            E("\tmovzbl (%r10), %s", aG32(0));
        } else {
            E("\tmovzbl %s, %s", slotMem(cloSlot).c_str(), aG32(0));
        }
        ES("\tcall qotrt_fail_not_callable");
        E("%s:", lDone.c_str());
    }

    void emitFieldGet(const LirInstr& i) {
        const std::string lNull = lab("fldnull");
        const std::string lDone = lab("flddone");
        const int32_t src = i.a;
        if (isRefSlot(src)) {
            addrOf(src, "%r10");
            E("\tcmpb $%d, (%%r10)", VT_OBJ);
            E("\tjne %s", lNull.c_str());
            ES("\tmovq 8(%r10), %rax");
        } else {
            E("\tcmpb $%d, %s", VT_OBJ, slotMem(src).c_str());
            E("\tjne %s", lNull.c_str());
            E("\tmovq %s, %%rax", slotMem(src, 8).c_str());
        }
        // rax = QObj*（tid@0）；qotrt_types 行距 32B —— tid<<5。
        ES("\tmovslq (%rax), %rcx");
        ES("\tshlq $5, %rcx");
        ES("\tleaq qotrt_types(%rip), %r10");
        ES("\tmovq 16(%r10,%rcx,1), %r11");  // foff 数组指针
        E("\tmovslq %d(%%r11), %%rcx", i.pred * 4);
        ES("\ttestl %ecx, %ecx");
        E("\tjs %s", lNull.c_str());
        // 元素地址 = rax + 8 + off*16（两次 leaq）
        ES("\tleaq 8(%rax,%rcx,8), %r11");
        ES("\tleaq (%r11,%rcx,8), %r11");
        ES("\tmovq (%r11), %rax");
        ES("\tmovq 8(%r11), %rdx");
        storeVFromRaxRdx(i.dst);
        E("\tjmp %s", lDone.c_str());
        E("%s:", lNull.c_str());
        storeImmV(i.dst, VT_NULL, 0);
        E("%s:", lDone.c_str());
    }

    void emitFieldSet(const LirInstr& i) {
        const std::string lDone = lab("fldsdone");
        const int32_t src = i.a;
        if (isRefSlot(src)) {
            addrOf(src, "%r10");
            E("\tcmpb $%d, (%%r10)", VT_OBJ);
            E("\tjne %s", lDone.c_str());
            ES("\tmovq 8(%r10), %rax");
        } else {
            E("\tcmpb $%d, %s", VT_OBJ, slotMem(src).c_str());
            E("\tjne %s", lDone.c_str());
            E("\tmovq %s, %%rax", slotMem(src, 8).c_str());
        }
        ES("\tmovslq (%rax), %rcx");
        ES("\tshlq $5, %rcx");
        ES("\tleaq qotrt_types(%rip), %r10");
        ES("\tmovq 16(%r10,%rcx,1), %r11");
        E("\tmovslq %d(%%r11), %%rcx", i.pred * 4);
        ES("\ttestl %ecx, %ecx");
        E("\tjs %s", lDone.c_str());
        ES("\tleaq 8(%rax,%rcx,8), %r11");
        ES("\tleaq (%r11,%rcx,8), %r11");
        loadVToRaxRdx(i.c);
        ES("\tmovq %rax, (%r11)");
        ES("\tmovq %rdx, 8(%r11)");
        E("%s:", lDone.c_str());
    }

    void emitMakeDict(const LirInstr& i, int pc) {
        const int ret = siteAt(siteRet_, pc);
        // d = qotrt_dict_new()（内部版无参 V16 → sret：&ret）
        E("\tleaq %d(%%rsp), %s", ret, aG64(0));
        ES("\tcall qotrt_dict_new");
        copyVFromSite(ret, i.dst);
        for (int k = 0; k < i.argc; k++) {
            const int32_t keyS = i.args[(size_t)(2 * k)];
            const int32_t valS = i.args[(size_t)(2 * k + 1)];
            const std::string lDone = lab("mkdd");
            // if (key.t == VT_STR) { *dict_at(...) = v; }
            if (isRefSlot(keyS)) {
                addrOf(keyS, "%r10");
                E("\tcmpb $%d, (%%r10)", VT_STR);
                E("\tjne %s", lDone.c_str());
            } else {
                E("\tcmpb $%d, %s", VT_STR, slotMem(keyS).c_str());
                E("\tjne %s", lDone.c_str());
            }
            // hash = qotrt_vhash(&key)（先算 —— 调用破坏实参寄存器）
            if (isRefSlot(keyS)) {
                addrOf(keyS, aG64(0));
            } else {
                E("\tleaq %s, %s", slotMem(keyS).c_str(), aG64(0));
            }
            ES("\tcall qotrt_vhash");
            E("\tmovq %%rax, %s", aG64(3));  // hash = 第 4 参
            // 第 1 参 = (QDict*)dst.u.p
            if (isRefSlot(i.dst)) {
                addrOf(i.dst, "%r10", /*intoPayload=*/true);
                E("\tmovq (%r10), %s", aG64(0));
            } else {
                E("\tmovq %s, %s", slotMem(i.dst, 8).c_str(), aG64(0));
            }
            // 第 2/3 参 = kk->s, kk->len（QStr：len@0, cap@4, s@8, hash@16）
            if (isRefSlot(keyS)) {
                addrOf(keyS, "%r10", /*intoPayload=*/true);
                ES("\tmovq (%r10), %r10");
            } else {
                E("\tmovq %s, %%r10", slotMem(keyS, 8).c_str());
            }
            E("\tmovq 8(%r10), %s", aG64(1));
            E("\tmovl 0(%r10), %s", aG32(2));
            ES("\tcall qotrt_dict_at");
            // *rax = val（16B）
            if (isRefSlot(valS)) {
                addrOf(valS, "%r11");
                ES("\tmovq (%r11), %rdx");
                ES("\tmovq 8(%r11), %rcx");
                ES("\tmovq %rdx, (%rax)");
                ES("\tmovq %rcx, 8(%rax)");
            } else {
                E("\tmovq %s, %%rdx", slotMem(valS).c_str());
                E("\tmovq %s, %%rcx", slotMem(valS, 8).c_str());
                ES("\tmovq %rdx, (%rax)");
                ES("\tmovq %rcx, 8(%rax)");
            }
            E("%s:", lDone.c_str());
        }
    }

    void emitOmethod(const LirInstr& i, int pc) {
        const int argsSite = siteAt(siteArgs_, pc);
        const int ret = siteAt(siteRet_, pc);
        fillArgsSite(i.args, argsSite);
        const std::string lFallback = lab("omfb");
        const std::string lDone = lab("omdone");
        const std::string onone = lab("omonone");
        // receiver = args[0]（站首槽）
        E("\tcmpb $%d, %d(%%rsp)", VT_OBJ, argsSite);
        E("\tjne %s", lFallback.c_str());
        E("\tmovq %d(%%rsp), %%rax", argsSite + 8);  // QObj*
        ES("\tmovslq (%rax), %rcx");
        ES("\tshlq $5, %rcx");
        ES("\tleaq qotrt_types(%rip), %r10");
        ES("\tmovq 24(%r10,%rcx,1), %r11");  // mfns 数组（行距 32B）
        E("\tmovq %d(%%r11), %%r11", i.pred * 8);  // mfns[mid]
        ES("\ttestq %r11, %r11");
        E("\tje %s", onone.c_str());
        // 调 mfns[mid](&ret, args, argc, depth+1, 0)
        if constexpr (kSysV) {
            ES("\txorl %r8d, %r8d");  // env = 0（第 5 参寄存器）
        } else {
            ES("\tmovq $0, 32(%rsp)");
        }
        emitDepthPlus1();
        E("\tleaq %d(%%rsp), %s", argsSite, aG64(1));
        E("\tmovl $%d, %s", i.argc, aG32(2));
        E("\tleaq %d(%%rsp), %s", ret, aG64(0));
        ES("\tcall *%r11");
        copyVFromSite(ret, i.dst);
        E("\tjmp %s", lDone.c_str());
        E("%s:", onone.c_str());
        storeImmV(i.dst, VT_NULL, 0);
        E("\tjmp %s", lDone.c_str());
        // ---- 退路（receiver 非 OBJ）：内置 / 用户函数
        E("%s:", lFallback.c_str());
        const std::string nm =
            (0 <= i.name_idx && i.name_idx < (int)nt_->size())
                ? (*nt_)[(size_t)i.name_idx]
                : std::string();
        const char* suffix = aotBuiltinSymbol(nm);
        if (suffix != nullptr) {
            if (nm == "output") {
                E("\tleaq %d(%%rsp), %s", argsSite, aG64(0));
                E("\tmovl $%d, %s", i.argc, aG32(1));
                ES("\tcall qotrt_output");
                storeImmV(i.dst, VT_NULL, 0);
            } else {
                E("\tleaq %d(%%rsp), %s", ret, aG64(0));
                E("\tleaq %d(%%rsp), %s", argsSite, aG64(1));
                E("\tmovl $%d, %s", i.argc, aG32(2));
                E("\tcall qotrt_%s", suffix);
                copyVFromSite(ret, i.dst);
            }
        } else {
            auto it = fnByName_.find(nm);
            if (it == fnByName_.end()) {
                const bool isMethod =
                    prog_->hasObjMeta &&
                    prog_->objmeta.methodIds.count(nm) != 0;
                if (isMethod) {
                    storeImmV(i.dst, VT_NULL, 0);
                } else {
                    throw NativeError(
                        "方法调用 " + nm +
                        "() 的退路解析失败：既不是 AOT 支持的内置，也不是用户"
                        "函数或类方法");
                }
            } else {
                const LirFunction* calleeF = it->second;
                if (nativeHasEnv(*calleeF)) {
                    if (curHasEnv_) {
                        E("\tmovq %d(%%rsp), %%rax", lay_.env0);
                    } else {
                        ES("\txorl %eax, %eax");
                    }
                    if constexpr (kSysV) {
                        E("\tmovq %%rax, %s", aG64(4));
                    } else {
                        ES("\tmovq %rax, 32(%rsp)");
                    }
                } else if constexpr (kSysV) {
                    ES("\txorl %r8d, %r8d");
                } else {
                    ES("\tmovq $0, 32(%rsp)");
                }
                emitDepthPlus1();
                E("\tleaq %d(%%rsp), %s", argsSite, aG64(1));
                E("\tmovl $%d, %s", i.argc, aG32(2));
                E("\tleaq %d(%%rsp), %s", ret, aG64(0));
                E("\tcall qot_u_%s", cSanitizeName(nm).c_str());
                copyVFromSite(ret, i.dst);
            }
        }
        E("%s:", lDone.c_str());
    }

    // ================================================================ main/init
    void emitMainCrt() {
        ES("");
        ES("\t.text");
        ES("\t.globl main");
        if constexpr (kSysV) {
            ES("\t.type main, @function");
        } else {
            ES("\t.def main; .scl 2; .type 32; .endef");
        }
        ES("main:");
        if constexpr (kSysV) {
            // SysV main：edi=argc, rsi=argv（qotrt_init_args 同参序，寄存器直通）。
            ES("\tpushq %rbp");
            ES("\tmovq %rsp, %rbp");
            ES("\tsubq $48, %rsp");
            ES("\tmovl %edi, %edi");
            ES("\tcall qotrt_init_args");
        } else {
            ES("\t.seh_proc main");
            ES("\tpushq %rbp");
            ES("\t.seh_pushreg %rbp");
            ES("\tmovq %rsp, %rbp");
            ES("\t.seh_setframe %rbp, 0");
            ES("\tsubq $48, %rsp");
            ES("\t.seh_stackalloc 48");
            ES("\t.seh_endprologue");
            // qotrt_init_args(argc, argv)：Win64 main 的 ecx/rdx 直通。
            ES("\tmovl %ecx, %ecx");
            ES("\tcall qotrt_init_args");
        }
        ES("\tcall qotrt_init_limits");
        ES("\tcall qotrt_init_consts");
        // qot_main(&r, 0, 0)
        E("\tleaq 32(%%rsp), %s", aG64(0));
        E("\txorl %s, %s", aG32(1), aG32(1));
        E("\txorl %s, %s", aG32(2), aG32(2));
        ES("\tcall qot_main");
        ES("\txorl %eax, %eax");
        // leave 等价 —— ret 弹 [rbp+8] 返回地址
        ES("\tmovq %rbp, %rsp");
        ES("\tpopq %rbp");
        ES("\tret");
        if constexpr (!kSysV) {
            ES("\t.seh_endproc");
        }
    }

    void emitInitConsts() {
        ES("");
        ES("\t.text");
        ES("\t.globl qotrt_init_consts");
        if constexpr (kSysV) {
            ES("\t.type qotrt_init_consts, @function");
        } else {
            ES("\t.def qotrt_init_consts; .scl 2; .type 32; .endef");
        }
        ES("qotrt_init_consts:");
        if constexpr (kSysV) {
            ES("\tsubq $56, %rsp");
        } else {
            ES("\t.seh_proc qotrt_init_consts");
            ES("\tsubq $56, %rsp");
            ES("\t.seh_stackalloc 56");
            ES("\t.seh_endprologue");
        }
        E("\tmovl $%d, qotrt_nconsts(%%rip)", (int)consts_.size());
        E("\tmovl $%d, %s",
          std::max(16, (int)consts_.size() * 16), aG32(0));
        ES("\tcall qotrt_xalloc");
        ES("\tmovq %rax, qotrt_consts(%rip)");
        ES("\tmovq %rax, %r10");  // 池基址
        for (size_t idx = 0; idx < consts_.size(); idx++) {
            const LirConstVal& v = consts_[idx];
            const int off16 = (int)idx * 16;
            if (v.kind == LirConstVal::Kind::Bool) {
                E("\tmovabsq $%llu, %%rax",
                  (unsigned long long)bitsOfDouble(v.b ? 1.0 : 0.0));
                E("\tmovb $%d, %d(%%r10)", VT_BOOL, off16);
                E("\tmovq %%rax, %d(%%r10)", off16 + 8);
            } else if (v.kind == LirConstVal::Kind::Int && !v.big && !numLegacyMode()) {
                // 【S3】整数字面量落池 = VT_INT（payload 就是 i64 本身）
                E("\tmovabsq $%llu, %%rax", (unsigned long long)(uint64_t)v.i);
                E("\tmovb $%d, %d(%%r10)", VT_INT, off16);
                E("\tmovq %%rax, %d(%%r10)", off16 + 8);
            } else if (v.kind == LirConstVal::Kind::Int ||
                       v.kind == LirConstVal::Kind::Float) {
                double d = 0.0;
                if (v.kind == LirConstVal::Kind::Float) {
                    d = v.f;
                } else if (v.big) {
                    d = std::strtod(v.bigText.c_str(), nullptr);
                } else {
                    d = (double)v.i;
                }
                E("\tmovabsq $%llu, %%rax", (unsigned long long)bitsOfDouble(d));
                E("\tmovb $%d, %d(%%r10)", VT_NUM, off16);
                E("\tmovq %%rax, %d(%%r10)", off16 + 8);
            } else if (v.kind == LirConstVal::Kind::Str) {
                std::string lid;
                rdataQ(v.s + std::string(1, '\0'), 1, &lid);
                // qotrt_str_shared(s, len, 0) sret：&tmp, s, len, 0
                E("\tmovq $0, %s", aG64(3));
                E("\tmovl $%d, %s", (int)v.s.size(), aG32(2));
                E("\tleaq %s(%%rip), %s", lid.c_str(), aG64(1));
                E("\tleaq 32(%%rsp), %s", aG64(0));  // tmp（帧内暂存）
                ES("\tcall qotrt_str_shared");
                ES("\tmovq 32(%rsp), %rax");
                ES("\tmovq 40(%rsp), %rdx");
                // 【FIX-D】%r10 是易失寄存器，上面的调用会毁掉它 —— 不重载池基址
                // 就会拿它去写常量池（野指针写）。常量池 ≤6144 走 slab 分配时
                // 内部不深入 MSVCRT，侥幸没踩；一旦超过 6144 走 malloc（例如
                // 192 个函数 = 385 条常量 = 6160 字节）就整片写飞 →
                // 0xC0000374 堆损坏 / 0xC0000005。
                ES("\tmovq qotrt_consts(%rip), %r10");
                E("\tmovq %%rax, %d(%%r10)", off16);
                E("\tmovq %%rdx, %d(%%r10)", off16 + 8);
            } else {
                // VMCode/None/Bytes → null 占位（与 cgen 同律）
                E("\tmovb $%d, %d(%%r10)", VT_NULL, off16);
                ES("\txorl %eax, %eax");
                E("\tmovq %%rax, %d(%%r10)", off16 + 8);
            }
        }
        ES("\taddq $56, %rsp");
        ES("\tret");
        if constexpr (!kSysV) {
            ES("\t.seh_endproc");
        }
    }

    void emitTables() {
        // ---- qot_clo_fns / qotrt_clo_count（.data：条目=函数地址）----
        ES("");
        ES("\t.data");
        ES("\t.align 8");
        ES("\t.globl qotrt_clo_count");
        if constexpr (kSysV) {
            ES("\t.type qotrt_clo_count, @object");
        } else {
            ES("\t.def qotrt_clo_count; .scl 2; .type 4; .endef");
        }
        ES("qotrt_clo_count:");
        E("\t.long %d", (int)cloIndex_.size());
        ES("\t.globl qot_clo_fns");
        if constexpr (kSysV) {
            ES("\t.type qot_clo_fns, @object");
        } else {
            ES("\t.def qot_clo_fns; .scl 2; .type 21; .endef");
        }
        ES("\t.align 8");
        ES("qot_clo_fns:");
        if (!cloIndex_.empty()) {
            for (const auto& kv : cloIndex_) {
                E("\t.quad qot_u_%s", cSanitizeName(kv.first).c_str());
            }
        } else {
            ES("\t.quad 0");
        }
        // ---- qotrt_types / qotrt_ntypes（只读数据）----
        // SysV：qotrt_types 内含 mfns 指针、mfns 内含函数地址 —— PIE 下
        // .rodata 的 R_X86_64_64 会造 TEXTREL（加载即崩），须落
        // .data.rel.ro（链接后只读、加载期可重定位）。
        const bool hasMeta = prog_->hasObjMeta;
        const size_t nClasses = hasMeta ? prog_->objmeta.classes.size() : 0;
        ES("");
        if constexpr (kSysV) {
            ES("\t.section .data.rel.ro");
        } else {
            ES("\t.section .rdata,\"dr\"");
        }
        ES("\t.globl qotrt_ntypes");
        if constexpr (kSysV) {
            ES("\t.type qotrt_ntypes, @object");
        } else {
            ES("\t.def qotrt_ntypes; .scl 2; .type 4; .endef");
        }
        ES("\t.align 4");
        ES("qotrt_ntypes:");
        E("\t.long %d", (int)nClasses);
        if (nClasses == 0) {
            std::string empty;
            rdataQ(std::string(1, '\0'), 1, &empty);
            ES("\t.globl qotrt_types");
            if constexpr (kSysV) {
                ES("\t.type qotrt_types, @object");
            } else {
                ES("\t.def qotrt_types; .scl 2; .type 21; .endef");
            }
            ES("\t.align 8");
            ES("qotrt_types:");
            E("\t.quad %s", empty.c_str());
            ES("\t.long 0");
            ES("\t.long 0");
            ES("\t.quad 0");
            ES("\t.quad 0");
            return;
        }
        const LirObjMeta& meta = prog_->objmeta;
        const int nf = std::max(1, meta.nfields);
        const int nmth = std::max(1, meta.nmethods);
        std::vector<std::string> foffLabels, mfnsLabels, nameLabels;
        for (const LirObjClass& cls : meta.classes) {
            std::vector<int32_t> fo((size_t)nf, -1);
            for (size_t off = 0; off < cls.fields.size(); off++) {
                auto it = meta.fieldIds.find(cls.fields[off]);
                if (it != meta.fieldIds.end() && 0 <= it->second &&
                    it->second < nf) {
                    fo[(size_t)it->second] = (int32_t)off;
                }
            }
            std::string bytes;
            bytes.resize(fo.size() * 4);
            for (size_t j = 0; j < fo.size(); j++) {
                int32_t x = fo[j];
                std::memcpy(&bytes[j * 4], &x, 4);
            }
            // Python：flid = self.lab('FOFF') 直接入 rdata（非 rdata_q 前缀）。
            const std::string flid = lab("FOFF");
            rdata_.emplace_back(flid, bytes, 4);
            foffLabels.push_back(flid);
            std::vector<std::string> row((size_t)nmth, "0");
            for (const auto& mv : cls.methods) {
                auto it = meta.methodIds.find(mv.first);
                if (it != meta.methodIds.end() && 0 <= it->second &&
                    it->second < nmth) {
                    row[(size_t)it->second] = "qot_u_" + cSanitizeName(mv.second);
                }
            }
            // 方法指针条目经重定位 → 文本 .quad（as 处理 ADDR64）
            const std::string mlid = lab("MFNS");
            if constexpr (kSysV) {
                ES("\t.section .data.rel.ro");
            } else {
                ES("\t.section .rdata,\"dr\"");
            }
            ES("\t.align 8");
            E("%s:", mlid.c_str());
            for (const std::string& x : row) {
                E("\t.quad %s", x.c_str());
            }
            mfnsLabels.push_back(mlid);
            std::string nlid;
            rdataQ(cls.name + std::string(1, '\0'), 1, &nlid);
            nameLabels.push_back(nlid);
        }
        ES("\t.globl qotrt_types");
        if constexpr (kSysV) {
            ES("\t.type qotrt_types, @object");
        } else {
            ES("\t.def qotrt_types; .scl 2; .type 21; .endef");
        }
        ES("\t.align 8");
        ES("qotrt_types:");
        for (size_t k = 0; k < meta.classes.size(); k++) {
            E("\t.quad %s", nameLabels[k].c_str());
            E("\t.long %d", (int)meta.classes[k].fields.size());
            ES("\t.long 0");
            E("\t.quad %s", foffLabels[k].c_str());
            E("\t.quad %s", mfnsLabels[k].c_str());
        }
    }

    void emitRdata() {
        if (rdata_.empty()) return;
        ES("");
        if constexpr (kSysV) {
            ES("\t.section .rodata");
        } else {
            ES("\t.section .rdata,\"dr\"");
        }
        for (const auto& rd : rdata_) {
            E("\t.align %d", std::max(1, rd.align));
            E("%s:", rd.lid.c_str());
            const std::string& data = rd.data;
            for (size_t k = 0; k < data.size(); k += 16) {
                const size_t end = std::min(data.size(), k + 16);
                std::string line = "\t.byte ";
                for (size_t j = k; j < end; j++) {
                    if (j != k) line += ", ";
                    line += std::to_string((unsigned char)data[j]);
                }
                ES(std::move(line));
            }
        }
    }

    struct RdataEntry {
        std::string lid;
        std::string data;
        int align = 1;
        RdataEntry(std::string l, std::string d, int a)
            : lid(std::move(l)), data(std::move(d)), align(a) {}
    };

    static bool dbgTimeOn() {
        static const bool on = [] {
            const char* v = std::getenv("QOT_DBG_TIME");
            return v != nullptr && std::strcmp(v, "1") == 0;
        }();
        return on;
    }

    // 内部分相位账本（QOT_DBG_TIME=1 收尾打印一次；无条件累加，开销 ~ns 级）。
    double tPlan_ = 0, tWin_ = 0, tEmit_ = 0;

    const LirProgram* prog_;
    const std::vector<LirConstVal>& consts_;
    std::unordered_map<std::string, const LirFunction*> fnByName_;
    std::unique_ptr<Cgen> ana_;
    bool doAppend_ = true;
    bool doFra_ = true;
    std::shared_ptr<FastPlanner> fast_;
    int nfast_ = 0;
    int nfuncFid_ = 0;
    std::map<std::string, int> cloIndex_;
    int gUpper_ = 0;
    std::vector<std::string> lines_;
    int labCt_ = 0;
    std::vector<RdataEntry> rdata_;
    std::string symG_;

    // ---- 当前函数发射状态（严格 per-function）----
    bool isMain_ = false;
    bool curHasEnv_ = false;
    bool curHasTry_ = false;
    const LirFunction* curF_ = nullptr;   // 【可鉴符】typed 槽判据取当前函数表
    const std::vector<std::string>* nt_ = nullptr;
    int fid_ = 0;
    std::unordered_map<int, int> siteArgs_, siteRet_, siteLd_;
    std::unordered_map<int32_t, const char*> fReg_;
    std::unordered_map<int, std::vector<int32_t>> fraCallLive_;
    FrameLayout lay_{0, 0, 0};
    std::vector<std::string> smem_, smem8_, fmem_;  // 帧地址查表（per-function）
    std::vector<int> tryStack_;
    std::vector<int> depths_;     // 运行期着陆点深度（F-EXDEPTH）
    std::vector<int> depthsLin_;  // 线性深度（旧口径；min 的保守侧）
    std::unordered_map<int32_t, std::vector<int>> fReaders_;
    std::unordered_map<const LirFunction*, FlowCtx> flowCtx_;  // 函数流缓存
    std::string calleeSym_;  // emitCall 的 call 目标符号（保活 c_str()）
    std::vector<int32_t> scratch_;
    std::vector<std::string> emptyStrs_;
};

}  // namespace

std::string nativeGenerateAsm(const LirProgram& prog,
                              const std::map<std::string, LirFunction>* fastSnaps) {
    if (std::getenv("QOT_DUMP_LIR") != nullptr &&
        std::strcmp(std::getenv("QOT_DUMP_LIR"), "1") == 0) {
        const std::string d = prog.dump();
        std::fwrite(d.data(), 1, d.size(), stderr);
        std::fputc('\n', stderr);
    }
    NativeCg cg(&prog, fastSnaps);
    return cg.generate();
}

bool nativeUsesGui(const LirProgram& prog,
                   const std::map<std::string, LirFunction>* fastSnaps) {
    NativeCg cg(&prog, fastSnaps);
    return cg.usesGui();
}

}  // namespace qotc
