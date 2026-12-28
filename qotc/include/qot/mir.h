// QOT-MIR：唯一语义 IR（Rust Body/Terminator/Place/Operand 形态）。
// 跳转目标是 BlockId；终结符唯一持有后继边；不存在绝对 pc 整数。
// 所有 opcode 元数据/角色/目标/效果来自 qot/ops.def（生成 ops_gen.h / ops_visit.h）。
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "qot/diag.h"
#include "qot/idx.h"
#include "qot/ops_gen.h"
#include "qot/ty.h"

namespace qotc {

enum class MirPhase : uint8_t {
    PreOwnership = 0,  // ownership_elaborate 之前：禁止出现所有权指令
    PostOwnership = 1, // ownership_elaborate 之后：资源守恒可验证
    Ssa = 2,           // 附加 SSA 单定义/支配检查
};

enum class EdgeKind : uint8_t { Normal, Branch, Unwind };

enum class ProjectionKind : uint8_t {
    Field,    // arg = 字段序号
    Index,    // arg = 常量索引/参数槽（由 lower 约定）
    Downcast, // arg = 变体号
    Deref,
};

struct Projection {
    ProjectionKind kind = ProjectionKind::Field;
    uint32_t arg = 0;

    friend bool operator==(const Projection& a, const Projection& b) {
        return a.kind == b.kind && a.arg == b.arg;
    }
};

// Place = Local + 投影切片（投影存于 Body::projections）。
struct Place {
    LocalId local{};
    uint32_t proj_off = 0;
    uint32_t proj_len = 0;

    static Place of(LocalId l) {
        Place p;
        p.local = l;
        return p;
    }
    bool valid() const { return local.valid(); }
    bool has_projections() const { return proj_len != 0; }
};

struct OperandRange {
    uint32_t off = 0;
    uint32_t n = 0;
};

enum class ConstKind : uint8_t { Int, Float, Bool, None, Str };

struct ConstValue {
    ConstKind kind = ConstKind::None;
    int64_t i = 0;
    double f = 0.0;
    bool b = false;
    std::string s;

    static ConstValue make_int(int64_t v) {
        ConstValue c;
        c.kind = ConstKind::Int;
        c.i = v;
        return c;
    }
    static ConstValue make_float(double v) {
        ConstValue c;
        c.kind = ConstKind::Float;
        c.f = v;
        return c;
    }
    static ConstValue make_bool(bool v) {
        ConstValue c;
        c.kind = ConstKind::Bool;
        c.b = v;
        return c;
    }
    static ConstValue make_none() {
        ConstValue c;
        c.kind = ConstKind::None;
        return c;
    }
    static ConstValue make_str(std::string v) {
        ConstValue c;
        c.kind = ConstKind::Str;
        c.s = std::move(v);
        return c;
    }
};

struct LocalDecl {
    Ty ty = nullptr;
    bool is_arg = false;
    bool is_user = false;
};

struct Rvalue {
    Op op = Op::Nop;       // rvalue 类别 opcode
    Ty result_ty = nullptr;
    Place a{};
    Place b{};
    OperandRange operands{};
    ConstId constant{};
    int32_t bin_op = 0;
    int32_t un_op = 0;
    SourceSpan span{};
};

struct Statement {
    Op op = Op::Nop;       // stmt 类别 opcode
    Place place{};         // 目标 Place；Assign 的 dst 也在这里
    Rvalue rvalue{};       // 仅 op==Assign 有效
    uint32_t disc = 0;     // SetDiscriminant 的判别式
    SourceSpan span{};
};

struct SwitchCase {
    ConstId value{};
    BlockId target{};
};

struct Terminator {
    Op op = Op::Unreachable;  // term 类别 opcode
    Place place{};            // Return 返回值 / Throw 异常值 / Call 目标 / DropTerm 位置
    OperandRange operands{};  // Call 实参（Body::operand_pool）
    BlockId target{};         // Goto / Call 正常 / DropTerm 正常
    BlockId unwind{};         // Call / DropTerm unwind cleanup；Throw cleanup
    uint32_t cases_off = 0;   // SwitchInt case 切片（Body::switch_cases）
    uint32_t cases_n = 0;
    BlockId otherwise{};      // SwitchInt 默认
    FuncId callee{};          // Call 直接被调者
    SourceSpan span{};
};

struct BlockData {
    std::vector<Statement> statements;
    Terminator terminator;
    SourceSpan span{};
};

struct Body {
    IndexVec<BlockId, BlockData> blocks;
    IndexVec<LocalId, LocalDecl> locals;
    // local 0 = 返回值槽；local 1..=argc = 参数；其余 = 槽/临时
    uint32_t arg_count = 0;
    FuncId func{};
    MirPhase phase = MirPhase::PreOwnership;

    // 指令引用的索引池（无 per-instruction vector/shared_ptr）
    std::vector<Place> operand_pool;
    IndexVec<ConstId, ConstValue> consts;
    std::vector<Projection> projections;
    std::vector<SwitchCase> switch_cases;

    // 前驱缓存（由 CfgEditor/rebuild_preds 维护；verify 交叉校验）
    std::vector<std::vector<BlockId>> preds;

    static BlockId entry() { return BlockId(0); }
    static LocalId return_local() { return LocalId(0); }
    LocalId arg_local(uint32_t i) { return LocalId(1 + i); }
};

// 独立重算后继前驱缓存（供 CfgEditor 与验证对照）。
void rebuild_preds(Body& body);
std::vector<BlockId> compute_rpo(const Body& body, std::vector<uint32_t>* rank_out = nullptr);
std::string dump_body(const Body& body);

// CfgEditor：改 CFG 只能通过它/终结符，自动维护前驱缓存（无绝对 pc 平移）。
class CfgEditor {
public:
    explicit CfgEditor(Body& body) : body_(body) {}

    BlockId add_block();
    void set_terminator(BlockId block, Terminator term);
    Statement& add_statement(BlockId block, Statement stmt);

    ConstId add_const(ConstValue value);
    OperandRange add_operands(const std::vector<Place>& places);
    uint32_t add_switch_cases(const std::vector<SwitchCase>& cases);

    void rebuild_preds() { qotc::rebuild_preds(body_); }
    Body& body() { return body_; }
    const Body& body() const { return body_; }

private:
    Body& body_;
};

#include "qot/ops_visit.h"

}  // namespace qotc
