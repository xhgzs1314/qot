// 编译期宏（qotc）—— 复刻 qot_macro.expand_program。
//
// 宏体是 QOT 代码（值语义）：形参收 AST 节点值（dict/array/标量），return
// 返回值经 valueToAst 落回 AST。C++ 侧用一个最小解释器执行宏体
// （literal/identifier/array/dict/index/binary/unary/var/assign/return/
// macro_call + 少量内置），覆盖官方 swap/unless 与语料中的用户宏。
#pragma once

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "qotc/ast.h"

namespace qotc {

struct MValue;
using MValuePtr = std::shared_ptr<MValue>;

struct MValue {
    enum class Kind : uint8_t { Null, Bool, Int, Float, String, Array, Dict };
    Kind kind = Kind::Null;
    bool b = false;
    int64_t i = 0;
    double f = 0.0;
    std::string s;
    std::vector<MValuePtr> arr;
    std::vector<std::pair<std::string, MValuePtr>> dict;
};

class MacroExpander {
  public:
    MacroExpander(Ast* ast, std::string filename);
    // 无宏节点时原样返回；否则就地展开并返回根。失败抛 CompileError(4000)。
    uint32_t expand(uint32_t root);

  private:
    using Env = std::unordered_map<std::string, MValuePtr>;
    struct MacroDef {
        std::vector<std::string> params;
        uint32_t bodyList = UINT32_MAX;
    };
    struct ExpandResult {
        bool isList = false;
        uint32_t node = 0;
        std::vector<uint32_t> list;
    };

    // ---- 值域转换
    MValuePtr slotToValue(const Slot& s);
    MValuePtr astToValue(uint32_t nodeId);
    MValuePtr astListToValue(uint32_t listId);
    Slot valueToAst(const MValuePtr& v);

    // ---- 最小解释器
    MValuePtr eval(uint32_t exprId, Env* env);
    bool execBlock(uint32_t listId, Env* env, MValuePtr* ret);
    bool execStmt(uint32_t stmtId, Env* env, MValuePtr* ret);
    MValuePtr expandBodyCall(uint32_t callId, Env* env);
    MValuePtr callBuiltin(const std::string& name, std::vector<MValuePtr> args,
                          uint32_t line);

    // ---- 展开器
    void collectMacros(uint32_t root);
    void registerBuiltinMacros();
    MValuePtr runMacro(const std::string& name, const std::vector<MValuePtr>& args,
                       uint32_t line);
    uint32_t walkBlock(uint32_t listId);
    std::vector<uint32_t> walkStmt(uint32_t stmtId);
    std::vector<uint32_t> expandCallStmt(uint32_t callId);
    ExpandResult expandCall(uint32_t callId, bool statementPos);
    uint32_t rewriteNode(uint32_t nodeId);
    uint32_t rewriteList(uint32_t listId);
    std::vector<uint32_t> rewriteItem(uint32_t nodeId);
    void fillLines(uint32_t nodeId);
    void fillLinesList(uint32_t listId);
    void tick();
    void enter();
    void leave();

    // ---- 官方宏体构造
    uint32_t mkNode(NodeKind k, uint32_t line, std::initializer_list<Slot> fields);
    uint32_t mkIdent(const std::string& name);
    uint32_t mkLitStr(const std::string& s);
    uint32_t mkLitInt(int64_t v);
    uint32_t mkLitNull();
    uint32_t mkDict(std::initializer_list<std::pair<const char*, uint32_t>> pairs);
    uint32_t mkArray(std::initializer_list<uint32_t> items);

    Ast* ast_;
    std::string filename_;
    std::unordered_map<std::string, MacroDef> macros_;
    int depth_ = 0;
    int64_t steps_ = 0;
    int depthLimit_ = 64;
    int64_t stepLimit_ = 1000000;
    int lineHint_ = 0;
};

// 快路径判定（CLI 用）：源里是否有宏声明/调用。
bool hasMacroNodes(Ast* ast, uint32_t root);

}  // namespace qotc
