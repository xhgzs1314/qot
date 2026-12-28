// QOT 语义分析（qotc）—— 逐条复刻 grammar.SemanticAnalyzer。
//
// 行为契约：
//   * 只做「软检查」：错误进 errors（不打印），fatal 标记静态可判错误；
//   * 类型面是粗粒度字符串（number/string/boolean/null/array/dict/object/
//     any/unknown/module/function/array_known）；
//   * require 会递归解析模块并登记顶层函数面（module 作用域）；
//   * 错误文本逐字一致（"语义错误: 行 N - ..." / "语义错误: ..."）。
#pragma once

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "qotc/ast.h"
#include "qotc/native_types.h"

namespace qotc {

struct VarInfo {
    std::string kind;  // var/const/function/param/loop_var/module/builtin_function/class
    bool readonly = false;
    std::string type = "any";
    std::vector<std::string> params;   // function
    std::string returnType = "any";    // function
    NativeType nativeType = NativeType::None;       // 可鉴符变量/形参
    NativeType nativeReturn = NativeType::None;     // 可鉴符函数返回
    std::vector<NativeType> nativeParams;           // 可鉴符函数形参
    // 【S2 · 前向声明】该条目是否由 collectTopLevelFuncs 预登记且尚未
    // 走到声明点。声明点据此免除"已重复定义"；若中途被 var/其它函数
    // 覆盖，新条目 predecl=false → 真冲突照旧报错（与 Python 侧用
    // 字典身份比对的判据等价）。
    bool predecl = false;
};

class Sema {
  public:
    Sema(Ast* ast, const std::string& baseDir, const std::string& sourceFile);

    bool analyze(uint32_t root, bool moduleUnit);
    const std::vector<std::string>& errors() const { return errors_; }
    bool fatal() const { return fatal_; }

  private:
    // 【S2】顶层函数签名表（两遍制第一遍）。主程序与模块单元同律：
    // 单位内名字/签名先行可见，调用点可在定义之前（相互递归亦然）。
    // QOT_FWD_DECL=0 关闭（退回"先定义后使用"）。
    void collectTopLevelFuncs(uint32_t root);
    std::string visit(uint32_t id);
    void visitList(uint32_t listId);
    void error(const std::string& msg, uint32_t nodeId);
    void warn(const std::string& msg, uint32_t nodeId);
    bool numberCanGetMaybe(uint32_t nodeId);
    void checkForStep(uint32_t stepId, uint32_t nodeId, bool seqForm);
    void registerModuleUnit(const std::string& moduleName, const std::string& libName);
    std::string resolveModulePath(const std::string& libName) const;
    void checkMethodBody(const std::string& cname, const std::string& mname,
                         const std::vector<std::string>& params, uint32_t bodyListId,
                         uint32_t nodeId);
    void checkModuleMember(const Slot& left, const std::string& member, const Slot& args,
                           uint32_t nodeId);

    // ------------------------------------------------------------ 可鉴符转换面
    // 【可鉴符 · 宽度等级表】四条 typed 边界（初值 / 实参 / return / 赋值）
    // 共用同一张判据表（nativeImplicitOk）。hint 是目标类型：整数字面量按它
    // 定型（README「窄化必须显式」只做到粗粒度类别，宽度和符号全丢——已修）。
    // 返回空串 = 通过；否则为错误原因（已含显式转换建议）。
    std::string typedConvProblem(NativeType target, const std::string& srcCoarse,
                                 uint32_t exprId);
    // 表达式在目标类型提示下的「原生态」：能证明则返回具体类型，否则 None
    // （None 表示退回旧粗粒度判据，不新增诊断）。err 非空时附带硬错误
    // （常量超出目标范围这类静态可判事实）。
    NativeType nativeExprType(uint32_t exprId, NativeType hint, std::string* err);

    std::string visitVarDeclaration(uint32_t id);
    std::string visitTypedVarDeclaration(uint32_t id);
    std::string visitConstDeclaration(uint32_t id);
    std::string visitAssignment(uint32_t id);
    std::string visitBinaryOp(uint32_t id);
    std::string visitIdentifier(uint32_t id);
    std::string visitLiteral(uint32_t id);
    std::string visitArray(uint32_t id);
    std::string visitArrayDeclaration(uint32_t id);
    std::string visitDict(uint32_t id);
    std::string visitDictDeclaration(uint32_t id);
    std::string visitFunctionCall(uint32_t id);
    std::string visitFunctionRef(uint32_t id);
    std::string visitUnaryOp(uint32_t id);
    std::string visitIfStatement(uint32_t id);
    std::string visitEifClause(uint32_t id);
    std::string visitElseClause(uint32_t id);
    std::string visitWhileStatement(uint32_t id);
    std::string visitForStatement(uint32_t id);
    std::string visitFuncDeclaration(uint32_t id);
    std::string visitTypedFuncDeclaration(uint32_t id);
    std::string visitMethodCall(uint32_t id);
    std::string visitStaticMethodCall(uint32_t id);
    std::string visitRequireStatement(uint32_t id);
    std::string visitTryStatement(uint32_t id);
    std::string visitThrowStatement(uint32_t id);
    std::string visitLambdaExpr(uint32_t id);
    std::string visitTernaryExpr(uint32_t id);
    std::string visitClassDeclaration(uint32_t id);
    std::string visitMacroDeclaration(uint32_t id);
    std::string visitMacroCall(uint32_t id);
    std::string visitFieldAccess(uint32_t id);
    std::string visitFieldAssignment(uint32_t id);
    std::string visitReturnStatement(uint32_t id);
    std::string visitAnnotation(uint32_t id);
    std::string visitArrayIndex(uint32_t id);

    Ast* ast_;
    std::string baseDir_;
    std::string sourceFile_;
    std::unordered_map<std::string, VarInfo> vars_;
    std::vector<std::string> errors_;
    bool fatal_ = false;
    bool requireif_ = false;
    bool warningEnabled_ = true;
    std::unordered_map<std::string, std::unordered_map<std::string, int>> moduleFuncs_;
    std::unordered_set<std::string> moduleLoading_;

    struct ClassInfo {
        std::vector<std::string> fields;
        std::unordered_map<std::string, std::pair<std::vector<std::string>, uint32_t>>
            methods;  // name -> (params, body list id)
    };
    std::unordered_map<std::string, ClassInfo> classes_;

    std::unordered_map<std::string, int> macroNames_;
    int fnDepth_ = 0;
    NativeType currentReturnNative_ = NativeType::None;  // 当前 typed 函数返回类型
    std::vector<std::pair<std::string, std::string>> m4Stack_;

   
    struct ParamSugar {
        int restIdx = -1;
        int required = 0;
    };
    std::unordered_map<std::string, ParamSugar> funcSugar_;   // 顶层函数
    std::unordered_map<std::string, int> methodRequired_;     // "类__方法" → 必填个数

    // 作用域回滚（替代 Python 的 variables.copy()/恢复）：
    // 进入作用域记 mark，作用域内的变量写入走 setScoped（记 undo），
    // 退出时逆序恢复。语义与整表快照等价，复杂度 O(改动数)。
    struct UndoEntry {
        std::string name;
        bool had = false;
        VarInfo old;
    };
    std::vector<UndoEntry> undo_;
    size_t beginScope() { return undo_.size(); }
    void endScope(size_t mark);
    void setScoped(const std::string& name, VarInfo info);
};

}  // namespace qotc
