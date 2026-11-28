// LIR v2 —— 块级容器 + 控制流/循环分析（lir2.py 的逐条复刻）。
//
// v2 不是新指令集：指令仍是 LirInstr、槽位语义不变，只是容器从「线性流 +
// 绝对跳转下标」升级为「块表 + 块号跳转」。所有需要插入/复制/重定向的变换
// （内联、guard 外提、循环版本化）都必须在 v2 上做，to_v1 单次布局回线性。
#pragma once

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "qotc/lir.h"

namespace qotc {

[[noreturn]] void cfgFail(const std::string& msg);

// ---- 操作数完备性总表（slot_ops / replace_vuse / rename_instr 三者同源）----
struct SlotOps {
    std::vector<int32_t> defV, useV, defF, useF;
};

SlotOps slotOps(const LirInstr& i);

// slot_ops 的无分配伴生（唯一真相源：slotOps 由它们拼装）。
// defV/defF 全表至多 1 个；use 用调用方缓冲（含 GLOBAL/UPVAL 位原样，可含 -1）。
bool defVOf(const LirInstr& i, int32_t* out);
bool defFOf(const LirInstr& i, int32_t* out);
void collectUseV(const LirInstr& i, std::vector<int32_t>* out);
void collectUseF(const LirInstr& i, std::vector<int32_t>* out);
bool isGlobalSlot(int32_t slot);

// 把指令 i 中**读取** v 槽 x 的操作数全部替换为 y，返回替换个数。
int replaceVuse(LirInstr& i, int32_t x, int32_t y);

// 按映射重命名一条指令的全部操作数（就地）；nmap 为名字表下标映射。
void renameInstr(LirInstr& i, const std::map<int32_t, int32_t>& vmap,
                 const std::map<int32_t, int32_t>& fmap,
                 const std::map<int32_t, int32_t>* nmap = nullptr);

// 深拷贝（含 args 与 _src_op 溯源下标）。
LirInstr cloneInstr(const LirInstr& i);

bool isTerminator(uint8_t op);
bool isBranch(uint8_t op);

struct Block {
    int id = 0;
    std::vector<LirInstr> instrs;  // 非终结器
    bool hasTerm = false;
    LirInstr term;
    std::vector<int> succs;
    std::vector<int> preds;
    int ft = -1;  // 条件分支的落下块（必须紧邻本块）

    std::vector<const LirInstr*> allInstrs() const;
    std::vector<LirInstr*> allInstrsMut();
};

struct Loop {
    int header = 0;
    std::set<int> body;  // 含 header
    std::vector<std::pair<int, int>> backEdges;  // [(tail, header)]
    int parent = -1;
    int size() const { return (int)body.size(); }
};

class Func2 {
  public:
    std::vector<Block> blocks;
    int entry = 0;
    std::string name;
    std::string kind = "main";
    int nSlotsV = 0;
    int nSlotsF = 0;
    int nBindSlots = 0;
    std::vector<std::string> reqNames;
    std::vector<std::string> nameTable;
    std::unordered_map<int, char> slotForms;
    std::vector<std::pair<int, int>> entryGuards;

    explicit Func2(const LirFunction& f) { adopt(f); }
    Func2() = default;

    void adopt(const LirFunction& f);

    // 一律用块号而不是 Block&：newBlock() 会 push_back，持有引用会悬垂（UB）。
    int newBlock();
    void link(int blkId, int succId);
    void unlink(int blkId, int succId);
    void retarget(int blkId, int oldSuccId, int newSuccId);
    int splitEdge(int blkId, int succId);  // 返回新块号
    void rebuildCfg();

    int instrCount() const;
    std::set<int> reachable();
    std::vector<int> rpo();
    std::map<int, int> computeIdom();
    bool dominates(const std::map<int, int>& idom, int a, int b) const;
    void computeLiveness(std::map<int, std::set<int32_t>>* liveIn,
                         std::map<int, std::set<int32_t>>* liveOut);
    std::vector<std::pair<int, int>> backEdges(const std::map<int, int>& idom) const;
    std::vector<Loop> naturalLoops(const std::map<int, int>& idom);
    std::vector<std::pair<int, int>> loopExits(const Loop& lp) const;
    std::vector<std::pair<int, int>> loopEntries(const Loop& lp) const;

    std::string dump() const;
};

// v1 ⇄ v2（to_v1 就地写回 f.instrs / n_slots_* / name_table）。
Func2 fromV1(const LirFunction& f);
void toV1(Func2& f2, LirFunction* f);

// 块布局顺序（lir2._layout：入口第一、每个条件分支的落下块紧随其后）。
// to_v1 与 SSA 的活区间（lir_ssa._intervals）共用同一真相源。
std::vector<int> layoutOrder(Func2& f2);

}  // namespace qotc
