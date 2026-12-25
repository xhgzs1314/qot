// QOT C 后端（lir_cgen.py 的逐条复刻）：LIR → 自包含 C++ 源文本。
//
// 三件套的兑现方式（与 Python 侧同一份设计）：
//   * 消 dispatch：LIR 线性指令流 → 直线 C 语句（switch 循环不复存在）；
//   * 消栈搬运：每个 LIR 槽 → 一个 C 局部变量（/O2 落寄存器），无 push/pop；
//   * 消间接调用：小函数已在 LIR 层内联，内置调用编译期绑定到 qotrt_* 符号。
//
// 逐字节纪律：本文件产出的文本必须与 Python `lir_cgen.generate()` **逐字节
// 一致**（缩进、空行、注释、甚至历史遗留的怪异缩进都在契约内）。
#pragma once

#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "qotc/lir.h"
#include "qotc/lir2.h"

namespace qotc {

inline constexpr const char* kCgenRuntimeInclude = "qot_aot_runtime_decl.h";

// N-04 快入口规模上限（lir_cgen.py 的同名常量）。
inline constexpr int kMaxFastArity = 8;
inline constexpr int kMaxFastInstrs = 400;

// Python lir_cgen.CgenError：确定性「AOT 不可编译」错误。
struct CgenError : std::exception {
    std::string msg;
    explicit CgenError(std::string m) : msg(std::move(m)) {}
    const char* what() const noexcept override { return msg.c_str(); }
};

// Python '%' 格式化的 C++ 对应（各发射 TU 共用；%s 传 const char*）。
std::string fmtQotc(const char* f, ...);
// Python `_cd`：double → C 字面量（所有立即数发射的唯一出口）。
std::string cLiteralDouble(double v);
// Python `_sanitize`：符号名净化（非字母数字 → '_'；首字符数字补 '_'）。
std::string cSanitizeName(const std::string& name);
// Python `qot_hash.qotrt_hash64_str`：常量键哈希（逐位复刻 C 运行时）。
uint64_t qotrtHash64(const std::string& bytes);
uint64_t qotrtHash64Str(const std::string& s);
// Python `qot_hash.c_literal`：0x%016XULL。
std::string cHashLiteral(uint64_t v);

// 槽位分类（lir_cgen 顶部三个小函数）。
bool isUpvalSlot(int32_t s);
int upvalLevels(int32_t s);
int upvalIdx(int32_t s);

// 一条指令在「槽角色」视角下的三分类（lir_cgen._slot_roles）。
struct InstrRoles {
    std::vector<int32_t> defs;
    std::vector<int32_t> reads;
    std::vector<int32_t> escapes;
    bool readsContains(int32_t s) const {
        for (int32_t x : reads) {
            if (x == s) return true;
        }
        return false;
    }
    bool defsContains(int32_t s) const {
        for (int32_t x : defs) {
            if (x == s) return true;
        }
        return false;
    }
};

class Cgen;
class FastPlanner;

// 单函数流分析缓存（lir_cgen._FuncFlow 的逐位等价实现）。
// 语义：reaching-definitions 的 per-槽 IN/OUT 不动点，按槽惰性计算并缓存。
class FuncFlow {
  public:
    FuncFlow(Cgen* cg, const LirFunction* f);

    // 旧 _reaching_defs_before 的替身：返回 target_pc 执行前可达的 x 定义 pc。
    std::vector<int32_t> reachingBefore(int32_t x, int targetPc) const;
    // `pc ∈ reaching_defs(x @ targetPc)` 的判定（免建集合）。
    bool reachesAt(int32_t x, int targetPc, int pc) const;

    const std::vector<InstrRoles>& roles() const { return roles_; }

  private:
    // 返回 (IN, OUT)（每块一个升序 def-pc 向量）；按槽惰性计算并缓存。
    const std::pair<std::vector<std::vector<int32_t>>,
                    std::vector<std::vector<int32_t>>>&
    slotFlow(int32_t x) const;

    const Cgen* cg_ = nullptr;
    const LirFunction* f_ = nullptr;
    const std::vector<LirInstr>* ins_ = nullptr;
    int n_ = 0;
    std::vector<std::pair<int, int>> blocks_;
    std::vector<int32_t> bidOf_;
    std::vector<std::vector<int32_t>> preds_;
    std::vector<std::vector<int32_t>> succB_;
    std::unordered_map<int32_t, std::vector<int32_t>> dmap_;  // 槽 → 定义 pc 升序
    std::vector<InstrRoles> roles_;
    // 槽 → (IN, OUT)（每块一个升序 pc 向量）
    mutable std::unordered_map<int32_t, std::pair<std::vector<std::vector<int32_t>>,
                                                  std::vector<std::vector<int32_t>>>>
        inout_;
};

// 裸档槽类型格（保守单值；冲突一律降级为 UNKNOWN）。
enum SlotVType : uint8_t {
    QVT_UNKNOWN = 0,
    QVT_NONE,
    QVT_NULL,
    QVT_BOOL,
    QVT_NUM,
    QVT_INT,
    QVT_STR,
    QVT_ARR,
    QVT_DICT,
    QVT_OTHER,
};

struct CgenOptions {
    // true = 安全档（现状：完整类型分派/边界/回边检查）；false = 裸档（默认）。
    bool safe = false;
};

class Cgen {
  public:
    Cgen(const LirProgram* prog, const std::map<std::string, LirFunction>* fastSnaps,
         const CgenOptions& opts = CgenOptions{});
    ~Cgen();

    // ---- 发射状态（Python 实例字段逐项对齐）----
    const LirProgram* prog = nullptr;
    std::vector<std::string> lines;
    std::string linkage = "static";  // split TU 模式改 "extern"
    std::vector<LirConstVal> consts;
    std::unordered_map<std::string, const LirFunction*> fnByName;
    std::unordered_map<const LirFunction*, std::vector<InstrRoles>> roleCache;
    std::unordered_map<const LirFunction*, std::set<int32_t>> appendEligibleCache;
    std::unordered_map<const LirFunction*, std::unique_ptr<FuncFlow>> flowCache;
    std::unordered_map<const LirFunction*, std::set<int>> jumpTargetCache;
    std::unordered_map<const LirFunction*, bool> hasEnvCache;
    // 裸档槽类型不动点：at[pc][slot] = 执行 pc 前该 v 槽的静态类型。
    std::unordered_map<const LirFunction*, std::vector<std::vector<uint8_t>>> typeCache;
    const std::vector<std::vector<uint8_t>>* curTypes = nullptr;
    std::map<std::pair<const LirFunction*, int>, bool> fusableCache;  // (f, cmp_pc) → ok
    std::map<std::string, int> cloIndex;                              // 闭包入口表下标
    std::shared_ptr<FastPlanner> fast;

    // A/B 开关（与 qot_cache.QOT_NO_SWITCHES 同源）。
    bool unsafeIndex = false;
    bool doAppend = true;
    bool doIdxFuse = true;
    bool doConstKey = true;
    int nConstKey = 0;
    // S3：QOT_NUM_LEGACY=1 → 关闭整数产生（字面量一律 double，旧输出格式）。
    bool numLegacyFlag = false;
    bool numLegacy() const { return numLegacyFlag; }
    // v3 裸档：默认删除静态可证类型上的动态分派与冗余保护；--safe 保留现状。
    bool safeMode = false;

    // 当前函数发射状态（严格 per-function）。
    std::string curEnv0;  // 'env0' 或空（无环境）
    // 【可鉴符】当前函数的原生类型信息（由 LirFunction 元数据复制）。
    const std::vector<NativeType>* curNativeSlots = nullptr;       // 当前函数局部/形参 typed 表
    const std::vector<NativeType>* curNativeGlobals = nullptr;     // 程序级 g[] typed 表
    NativeType curNativeReturn = NativeType::None;
    const std::vector<NativeType>* nativeTableFor(int32_t s) const {
        if (s >= 0 && (((uint32_t)s) & LIR_GLOBAL_BIT)) return curNativeGlobals;
        return curNativeSlots;
    }
    int nativeSlotIndex(int32_t s) const {
        if (s < 0) return -1;
        if (((uint32_t)s) & LIR_GLOBAL_BIT) return (int)(((uint32_t)s) & ~LIR_GLOBAL_BIT);
        return s;
    }
    bool isNativeSlot(int32_t s) const {
        const std::vector<NativeType>* tab = nativeTableFor(s);
        const int k = nativeSlotIndex(s);
        if (k < 0 || tab == nullptr || (size_t)k >= tab->size()) return false;
        NativeType t = (*tab)[(size_t)k];
        return t != NativeType::None && t != NativeType::Any;
    }
    NativeType nativeTypeOf(int32_t s) const {
        const std::vector<NativeType>* tab = nativeTableFor(s);
        const int k = nativeSlotIndex(s);
        if (k < 0 || tab == nullptr || (size_t)k >= tab->size()) return NativeType::None;
        return (*tab)[(size_t)k];
    }
    size_t curNativeSlotCount() const { return curNativeSlotTypes() ? curNativeSlotTypes()->size() : 0; }
    const std::vector<NativeType>* curNativeSlotTypes() const { return curNativeSlots; }
    std::string nativeSlotName(int32_t s) const;
    static std::string nativeSlotInit(NativeType t);
    bool nativeConstVal(const LirInstr& i, std::vector<std::string>* out);
    bool nativeArith(const LirInstr& i, std::vector<std::string>* out);
    // 【可鉴符】常量参与原生化（报告 §2 问题 A）：
    //   nativeConstOperand —— 纯常量槽 → C++ 字面量（整数/浮点，按目标类型定型）
    //   nativeOperand      —— 原生槽（同型）或常量槽 → 可直发的 C++ 表达式
    bool nativeConstOperand(int32_t slot, NativeType want, std::string* out);
    bool nativeOperand(int32_t slot, NativeType want, std::string* out);
    // 【可鉴符】逐点证明：该槽在本 pc 的 V16 tag 是否与该原生类型一致。
    // 槽号在 pass 后会被复用（一个槽先后装 i64 变量、字符串临时量……），
    // 只靠槽级类型表会把「字符串槽」当整数读 —— 必须按程序点取 QVT 证据。
    bool nativeValueAt(int32_t slot, NativeType t) const;
    // 【可鉴符】V16 镜像同步：通用（动态）发射路径只写 V16 槽；若该槽同时挂着
    // 原生局部量（nK），后续原生读会读到旧值（`i64 n = to_i64(x); n + n` 曾读 0）。
    std::string nativeMirrorFromV16(int32_t slot) const;
    // 【可鉴符】三档同一错误契约（报告 §4 问题 C）：
    //   typedArithGuardLine —— typed 整数 + - * 的 checked 判定（safe/直译器档）
    //   typedDivGuardLine   —— typed 整数 int_div/int_mod 的除零判定（三档）
    std::string typedArithGuardLine(const LirInstr& i);
    std::string typedDivGuardLine(const std::string& name, const LirInstr& i);
    // 【可鉴符】typed builtins 快路径：int_div/int_mod/bit_* 等直接对 nK 运算，
    // 免 V16 args[] 构建与拆装箱；不符合静态域条件时返回 false 走通用路径。
    bool nativeBuiltin(const std::string& name, const LirInstr& i,
                       std::vector<std::string>* out);
    std::string nativeShadowStore(int32_t slot) const;
    // 【可鉴符 · typed ABI】静态签名函数资格判定 / 符号 / 发射。
    // isTypedCallable(f)：返回类型与全部形参是静态原生类型、无 env、
    //   且函数体所有 RET_V 都落在同型 typed 槽上；否则退回动态 ABI。
    bool isTypedCallable(const LirFunction& f);
    std::string typedSymbol(const LirFunction& f) const;
    void emitTypedCore(const LirFunction& f, const std::string& sym);
    void emitTypedAdapter(const LirFunction& f, const std::string& sym);
    bool curStaticReturn = false;  // 静态核心内 RET_V 用 `return nK;`
    bool curVolatile = false;
    std::vector<std::string> tryStack;
    // 【S3.5】静态常量槽（全函数唯一 def 且为同一常量）→ 序言落地一次。
    std::map<int32_t, int32_t> curPureConsts;
    std::map<int32_t, int32_t> pureConstSlots(const LirFunction& f);
    std::string constInitLine(int32_t slot, int32_t idx) const;
    const LirFunction* curF = nullptr;
    int curPc = 0;
    std::vector<int> curDepths;     // 运行期着陆点深度（F-EXDEPTH）
    std::vector<int> curDepthsLin;  // 线性深度（旧口径；min 的保守侧）

    void emit(const std::string& s) { lines.push_back(s); }

    // ---- 裸档槽类型分析（cgen.cpp）----
    void computeSlotTypes(const LirFunction& f);
    uint8_t slotTypeAt(int32_t slot, int pc) const;

    // ---- 槽引用 ----
    std::string vref(int32_t slot) const;
    std::string va(int32_t slot) const;
    std::string vrefAddrOfUpval(int32_t slot) const;

    // ---- 常量池 ----
    void emitConsts();

    // ---- 函数 ----
    void collectCalls();
    void planClosures();
    bool fnHasEnv(const LirFunction& f);
    std::string symbol(const LirFunction& f) const;
    std::string symbolByName(const std::string& name) const;
    void emitFunc(const LirFunction& f, const std::string& sym, bool isMain);
    void emitFuncDecls(const LirFunction& f);

    // ---- 分析（cgen_flow.cpp）----
    void slotRoles(const LirInstr& i, const std::vector<std::string>& nt,
                   InstrRoles* out) const;
    const InstrRoles& rolesOf(const LirFunction& f, int pc);
    void cfgBlocks(const LirFunction& f, std::vector<std::pair<int, int>>* blocks,
                   std::vector<int32_t>* bidOf,
                   std::vector<std::vector<int32_t>>* succs) const;
    FuncFlow* flowOf(const LirFunction& f);
    std::vector<int32_t> reachingDefsBefore(const LirFunction& f, int32_t x, int targetPc);
    bool defRemovedReachesRead(const LirFunction& f, int32_t x, int pc,
                               const std::set<int>& pairPcs);
    bool isConstSlot(const LirFunction& f, int32_t slot, int depth = 0);
    const std::set<int32_t>& appendEligible(const LirFunction& f);
    bool cmpFusable(const LirFunction& f, int cmpPc, int32_t vd);
    bool cmpFusableUncached(const LirFunction& f, int cmpPc, int32_t vd);
    bool isJumpTarget(const LirFunction& f, int pc);
    int globalUpperBound();
    void slotsOf(const LirInstr& i, std::vector<int32_t>* out) const;

    // ---- 常量键折叠（E3）----
    std::string constKeyHash(int32_t slot, bool* folded);
    std::string keyhashExpr(int32_t slot, const std::string& rx);

    // ---- 融合发射（cgen_fuse.cpp）----
    int tryFusedCmpBranch(const LirFunction& f, int pc, std::vector<std::string>* out);
    int tryFusedArithBranch(const LirFunction& f, int pc, std::vector<std::string>* out);
    int tryF64Group(const LirFunction& f, int pc, std::vector<std::string>* out);
    int tryFusedIdxArith(const LirFunction& f, int pc, std::vector<std::string>* out);
    int tryAppendPattern(const LirFunction& f, int pc, std::vector<std::string>* out);
    void emitAppendCall(std::vector<std::string>* out, int32_t sSlot, int32_t rhsSlot,
                        int tag);
    bool builtinCore(const std::string& nm, const LirInstr& i, std::string* core) const;
    bool constDivisor(const std::vector<LirInstr>& ins, int k, int* out) const;

  private:
    void emitBody(const LirFunction& f, std::vector<std::string>* out,
                  const std::vector<std::string>& nt, bool isMain,
                  const char* depthParam);
    void emitTryUnwind(const LirInstr& i, int pc, std::vector<std::string>* out);
    void emitBackedgeTick(const LirInstr& i, int pc, std::vector<std::string>* out);
    std::vector<std::string> emitInstr(const LirFunction& f, const LirInstr& i,
                                       const std::vector<std::string>& nt, int pc,
                                       bool isMain, const char* depthParam);
    std::vector<std::string> emitConstVal(const LirInstr& i);
    std::vector<std::string> emitArithGen(const LirInstr& i);
    std::vector<std::string> emitUnaryGen(const LirInstr& i);
    std::vector<std::string> emitIndexGet(const LirInstr& i);
    std::vector<std::string> emitIndexSet(const LirInstr& i);
    std::vector<std::string> emitOmethod(const LirInstr& i,
                                         const std::vector<std::string>& nt, int pc,
                                         bool isMain, const char* depthParam);
};

// 槽集合的位向量实现（Python frozenset 的等价物；FastPlanner 的 must 数据流用）。
// 为什么不用 std::set：top = 全部槽，每块每轮都要拷贝/求交——std::set 的
// 节点分配把 240 模块的 FastPlanner 顶到 115ms（实测）；位向量是纯 memcpy。
// [0, nslots) 走位；GLOBAL/UPVAL/负槽（只可能被写入、读取时 is_g 已否决）
// 走 extra（罕见，空集零成本）。
struct SlotSet2 {
    int nslots = 0;
    std::vector<uint8_t> bits;
    std::set<int32_t> extra;

    SlotSet2() = default;
    explicit SlotSet2(int n) : nslots(n), bits((size_t)(n > 0 ? n : 0), 0) {}

    bool has(int32_t s) const {
        if (s >= 0 && s < nslots) return bits[(size_t)s] != 0;
        return extra.count(s) != 0;
    }
    void add(int32_t s) {
        if (s >= 0 && s < nslots) {
            bits[(size_t)s] = 1;
        } else {
            extra.insert(s);
        }
    }
    void erase(int32_t s) {
        if (s >= 0 && s < nslots) {
            bits[(size_t)s] = 0;
        } else {
            extra.erase(s);
        }
    }
    bool empty() const {
        if (!extra.empty()) return false;
        for (uint8_t b : bits) {
            if (b) return false;
        }
        return true;
    }
    bool operator==(const SlotSet2& o) const { return bits == o.bits && extra == o.extra; }
    bool operator!=(const SlotSet2& o) const { return !(*this == o); }
};

// ---- N-04 双体快速入口（lir_cgen.FastPlanner 的复刻）----
struct FastPlanInfo {
    Func2 f2;
    std::vector<std::vector<LirInstr>> bAll;  // 块 id → 指令（含终结器）
    int nbind = 0;
};

class FastPlanner {
  public:
    FastPlanner(const LirProgram* prog, const std::map<std::string, LirFunction>* snaps);

    bool externMode = false;  // Python: self.extern（split TU 去 static）
    std::map<std::pair<std::string, int>, bool> eligible;
    std::map<std::pair<std::string, int>, bool> retNum;
    std::map<std::pair<std::string, int>, FastPlanInfo> forms;
    std::map<std::string, std::set<int>> arities;
    std::map<std::string, Func2> snapF2;

    // 命中返回 true 并填 key（Python fast_key 的 C++ 形态）。
    bool fastKey(const std::string& name, int argc, std::pair<std::string, int>* key) const;
    std::string symbol(const std::string& name, int argc) const;
    // Python `self.fast.snaps[name]`：快入口函数体的 LirFunction（native 后端
    // 的 _emit_fast_func 要读 n_slots_v / name_table）。
    const LirFunction* snapOf(const std::string& name) const {
        if (snaps_ == nullptr) return nullptr;
        auto it = snaps_->find(name);
        return it == snaps_->end() ? nullptr : &it->second;
    }
    void emitDecls(std::vector<std::string>* E);
    void emitFastFuncs(std::vector<std::string>* E);
    void emitOne(std::vector<std::string>* E, const std::string& name, int argc);

  private:
    void solve();
    bool analyze(const std::string& name, int argc, bool* rnum, FastPlanInfo* out);
    void step(const LirInstr& i, SlotSet2* num, SlotSet2* boo,
              const std::string& callerName, bool* violated, bool* retNum);
    void emitFastInstr(std::vector<std::string>* E, const LirInstr& i,
                       const std::string& name);

    const LirProgram* prog_ = nullptr;
    const std::map<std::string, LirFunction>* snaps_ = nullptr;
};

// ---- 产物发射（cgen_out.cpp）----
std::string cgenGenerate(const LirProgram& prog, const std::string& sourceFile,
                         const std::map<std::string, LirFunction>* fastSnaps,
                         bool dllExports, const CgenOptions& opts = CgenOptions{});

struct SplitCtx {
    const LirProgram* prog = nullptr;
    std::unique_ptr<Cgen> cg;
    std::string sourceFile;
    std::unordered_map<const LirFunction*, std::string> fnTu;
    std::unordered_map<std::string, std::string> fnTuByName;
    std::string mainTu = "main";
    std::vector<std::string> modOrder;
    std::string header;
};

struct SplitBundle {
    std::string header;
    std::string main;
    std::vector<std::pair<std::string, std::string>> tus;
    std::vector<std::pair<std::string, std::string>> moduleMap;
};

std::shared_ptr<SplitCtx> cgenPrepareSplit(
    const LirProgram& prog, const std::string& sourceFile,
    const std::map<std::string, LirFunction>* fastSnaps,
    const std::map<std::string, std::string>* moduleOf,
    const CgenOptions& opts = CgenOptions{});
std::string cgenEmitSplitTu(SplitCtx* ctx, const std::string& tu, bool isMainTu);
SplitBundle cgenGenerateSplit(const LirProgram& prog, const std::string& sourceFile,
                              const std::map<std::string, LirFunction>* fastSnaps,
                              const std::map<std::string, std::string>* moduleOf,
                              const CgenOptions& opts = CgenOptions{});

}  // namespace qotc
