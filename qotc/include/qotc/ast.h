// QOT AST（qotc）—— 与 Python 的 tuple/list 形态一一对应的 arena 表示。
//
// 契约来源：grammar.py 的 64 条产生式 + 实测行号（见 docs 附录 A）。
// 行号纪律（逐条实测，不是推理）：
//   * 产生式第一个右部符号是「终止符」时，line = 该 token 行号；
//   * 第一个右部符号是「非终结符」时，line = 0（PLY 不传播非终结符 lineno）；
//   * eif_clause 取第二个符号（EIF token）的行号；
//   * for_statement 的 range_expr / stepped_expr 用 FOR 的行号；
//   * 复合赋值脱糖出的 binary_op / field_access 行号跟随语句行号。
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "qotc/common.h"

namespace qotc {

enum class NodeKind : uint16_t {
    Start = 0,
    Annotation,
    RequireStatement,
    TryStatement,
    ThrowStatement,
    LambdaExpr,
    Dict,
    DictEntry,  // 无名元组 (k, v [, line])：列表里统一成节点以便存储
    DictDeclaration,
    VarDeclaration,
    ConstDeclaration,
    BinaryOp,
    ClassDeclaration,
    Field,
    Method,
    FieldAccess,
    FieldAssignment,
    ArrayIndex,
    ArrayIndexChain,
    ArrayAssignment,
    Assignment,
    FunctionCallStatement,
    ArrayDeclaration,
    FunctionCall,
    FunctionRef,
    TernaryExpr,
    ForStatement,
    RangeExpr,
    SteppedExpr,
    ReturnStatement,
    FuncDeclaration,
    MethodCall,
    MethodCallStatement,
    Literal,
    Identifier,
    Parenthesized,
    Array,
    UnaryOp,
    StaticMethodCall,
    StaticMethodCallStatement,
    MacroDeclaration,
    MacroCall,
    MacroCallStatement,
    IfStatement,
    EifClause,
    ElseClause,
    WhileStatement,
    StopStatement,
    ContinueStatement,
    TryFinallyStatement,
    // 【可鉴符】静态原生域节点（追加，不打乱既有 kind 号）。
    // typed_var_declaration: {type, name, value}
    TypedVarDeclaration,
    // typed_func_declaration: {ret_type, name, param_types, params, body}
    //   param_types 与 params 均为 List，按位置一一对应。
    TypedFuncDeclaration,
    KindCount
};

// Python 侧的 kind 字符串（对拍 dump 直接用它）。
const char* kindName(NodeKind k);
// 字段数（不含 line）。
int kindFieldCount(NodeKind k);
// 字段名（宏按名读写节点）；越界/无名返回 nullptr。
const char* kindFieldName(NodeKind k, int index);
// kind 字符串 → NodeKind（未知返回 KindCount）。
NodeKind kindFromName(const char* name);

struct Slot {
    enum class Tag : uint8_t {
        Node = 0,
        List,
        Str,
        Bytes,
        Int,
        BigInt,  // 十进制文本存在字符串池（Python int 任意精度）
        Float,
        Bool,
        Null
    };
    Tag tag = Tag::Null;
    union {
        uint32_t idx;  // Node / List / Str / Bytes / BigInt
        int64_t ival;  // Int / Bool
        double fval;   // Float
    };

    // 默认零初始化：未赋值的字段随后被读取时得到 idx=0/ival=0（Null 语义），
    // 而不是随机字节（Node 的 f[] 数组默认构造会走到这里）。
    Slot() : tag(Tag::Null), ival(0) {}

    static Slot ofNode(uint32_t v) {
        Slot s;
        s.tag = Tag::Node;
        s.idx = v;
        return s;
    }
    static Slot ofList(uint32_t v) {
        Slot s;
        s.tag = Tag::List;
        s.idx = v;
        return s;
    }
    static Slot ofStr(uint32_t v) {
        Slot s;
        s.tag = Tag::Str;
        s.idx = v;
        return s;
    }
    static Slot ofBytes(uint32_t v) {
        Slot s;
        s.tag = Tag::Bytes;
        s.idx = v;
        return s;
    }
    static Slot ofInt(int64_t v) {
        Slot s;
        s.tag = Tag::Int;
        s.ival = v;
        return s;
    }
    static Slot ofBigInt(uint32_t v) {
        Slot s;
        s.tag = Tag::BigInt;
        s.idx = v;
        return s;
    }
    static Slot ofFloat(double v) {
        Slot s;
        s.tag = Tag::Float;
        s.fval = v;
        return s;
    }
    static Slot ofBool(bool v) {
        Slot s;
        s.tag = Tag::Bool;
        s.ival = v ? 1 : 0;
        return s;
    }
    static Slot null() { return Slot(); }
};

struct Node {
    NodeKind kind = NodeKind::Start;
    uint8_t nfields = 0;
    uint32_t line = 0;
    Slot f[6];
};

class Ast {
  public:
    Ast() {
        // 预分配：避免大文件（万行级）反复扩容拷贝 Node（百余字节/个）。
        nodes_.reserve(1u << 16);
        lists_.reserve(1u << 14);
        strings_.reserve(1u << 13);
        strIndex_.reserve(1u << 13);
    }

    uint32_t add(NodeKind kind, uint32_t line);
    void set(uint32_t node, int index, Slot v);
    // 【F-PARAMS】影子字段：索引 >= kindFieldCount 的槽位。**不进 dump、不进
    // 结构比较**（dump 只遍历 nfields），因此对拍闸门零影响；只承载编译期
    // 元数据（形参表的可变参下标 / 必填个数）。节点被重建时必须显式搬运
    // （astopt 的 optFunc/optClass、macro 的 rewriteNode 已处理）。
    void setShadow(uint32_t node, int index, Slot v) {
        if (index >= 0 && index < 6) nodes_[node].f[index] = v;
    }
    Slot shadow(uint32_t node, int index) const {
        if (index < 0 || index >= 6) return Slot::null();
        return nodes_[node].f[index];
    }
    void setLine(uint32_t node, uint32_t line) { nodes_[node].line = line; }
    uint32_t list(std::vector<Slot> items);
    uint32_t intern(const std::string& s);
    // 原地改写字符串池条目（模块符号 mangle 用；保持字符串 id 不变，
    // 节点/列表中的 Slot::Str 引用全部自动生效）。
    void setString(uint32_t id, const std::string& s);
    // 无去重追加（池合并用，保证 id = off + src_id 一一对应）。
    uint32_t appendString(const std::string& s);

    size_t nodeCount() const { return nodes_.size(); }
    size_t listCount() const { return lists_.size(); }
    size_t stringCount() const { return strings_.size(); }

    Node& nodeAt(uint32_t i) { return nodes_[i]; }
    const Node& nodeAt(uint32_t i) const { return nodes_[i]; }
    const std::vector<Slot>& listAt(uint32_t i) const { return lists_[i]; }
    const std::string& strAt(uint32_t i) const { return strings_[i]; }

    // 规范文本 dump（与 qotc/tools/dump_ast.py 逐字节一致）。
    std::string dump(uint32_t root, bool withLine) const;
    void dumpNode(std::string* out, uint32_t id, bool withLine) const;
    void dumpSlot(std::string* out, const Slot& s, bool withLine) const;

    uint32_t root = 0;

  private:
    std::vector<Node> nodes_;
    std::vector<std::vector<Slot>> lists_;
    std::vector<std::string> strings_;
    std::unordered_map<std::string, uint32_t> strIndex_;
};

// 带引号的规范字符串（dump 用）：转义反斜杠、双引号与控制字符。
std::string quoteDumpString(const std::string& s);

}  // namespace qotc
