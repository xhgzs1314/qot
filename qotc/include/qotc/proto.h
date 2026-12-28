// 协议绑定（qotc）—— 逐条复刻 qot_proto.bind_protocols。
//
// 11 个 dunder 的编译期静态绑定：类型已知（构造点推断）→ binary_op/array_index/
// for-in/output 改写为 method_call；类型未知 → 原样（既有定价）。
// 快路径：无类或无 dunder → 原样返回（零改写）。
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "qotc/ast.h"

namespace qotc {

class ProtoBinder {
  public:
    explicit ProtoBinder(Ast* ast) : ast_(ast) {}
    // 返回改写后的根节点（无类/无 dunder 时原样返回）。
    uint32_t bind(uint32_t root);

  private:
    struct ClassInfo {
        std::string name;
        std::vector<std::string> fields;
        std::unordered_set<std::string> methods;
        std::unordered_map<std::string, std::string> fieldTypes;  // fname -> 类名
        bool has(const std::string& m) const { return methods.count(m) != 0; }
    };
    // 作用域：名字 → 类名（空串 = 已知非类）
    using Scope = std::unordered_map<std::string, std::string>;
    struct ExprResult {
        uint32_t node = 0;
        std::string type;  // 类名或空
    };

    uint32_t node(const std::string& kind, std::initializer_list<Slot> fields);
    uint32_t mcall(uint32_t recv, const std::string& mname,
                   std::initializer_list<Slot> args);
    std::string tmpName(const std::string& stem);
    void collectClasses(uint32_t root);
    bool anyDunder() const;
    void collectFieldInits(const std::string& cname, uint32_t membersList);
    void scanMethodFieldWrites(const std::string& cname, uint32_t membersList);
    void scanFieldWritesStmts(uint32_t stmtsList, const Scope& scope, ClassInfo* info);
    std::string staticTypeOf(uint32_t exprId);

    std::vector<uint32_t> rwStmt(uint32_t stmtId, Scope* scope);
    uint32_t rwBlock(uint32_t stmtsList, Scope* scope);
    uint32_t rwEif(uint32_t eifList, Scope* scope);
    std::vector<uint32_t> rwArrayAssign(uint32_t stmtId, Scope* scope);
    std::vector<uint32_t> rwFor(uint32_t stmtId, Scope* scope);
    ExprResult rwExpr(uint32_t exprId, Scope* scope);
    ExprResult rwBinary(uint32_t exprId, Scope* scope);
    std::vector<uint32_t> rwExprList(uint32_t listId, Scope* scope);

    Ast* ast_;
    std::unordered_map<std::string, ClassInfo> classes_;
    int tmpCounter_ = 0;
};

}  // namespace qotc
