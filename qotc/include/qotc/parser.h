// QOT 递归下降 + Pratt 解析器（qotc）。
//
// 与 grammar.py 的对应关系：
//   * 64 条产生式 → 每个非终结符一个 parse 函数；
//   * 运算符优先级照抄 grammar.py 的 precedence 表（POW 右结合、UMINUS/BANG
//     右结合、三元右结合、AND/OR 与比较/加减/乘除左结合）；
//   * 行号按「首个右部符号是 token 才有行号，否则 0」的实测规则（见 ast.h）。
#pragma once

#include <string>
#include <vector>

#include "qotc/ast.h"
#include "qotc/lexer.h"

namespace qotc {

class Parser {
  public:
    Parser(const SourceFile& src, Ast* ast);

    // 解析整个文件，返回 root node id；语法错误抛 CompileError（code 1000）。
    uint32_t parseProgram();

  private:
    // ---- token 操作 ----
    void advance();
    bool isKw(const char* s) const;
    bool isOp(const char* s) const;
    bool isPunct(const char* s) const;
    bool isDictStart() const { return cur_.type == Tok::DictStart; }
    bool isDictEnd() const { return cur_.type == Tok::DictEnd; }
    bool isColon() const { return cur_.type == Tok::Colon; }
    bool isEof() const { return cur_.type == Tok::Eof; }

    void expectKw(const char* s);
    void expectOp(const char* s);
    void expectPunct(const char* s);
    std::string expectIdent();

    [[noreturn]] void fail(const Token& t);
    [[noreturn]] void failEof();
    std::string grammarTokenName(const Token& t) const;
    std::string tokenValueText(const Token& t) const;

    // ---- 节点构造 ----
    Slot mk(NodeKind k, uint32_t line);
    Slot mk(NodeKind k, uint32_t line, std::initializer_list<Slot> fields);
    Slot strSlot(const std::string& s);
    Slot listSlot(std::vector<Slot> items);

    
    void appendStmt(std::vector<Slot>* out, const Slot& s);
    std::string freshSynthetic(const char* tag);

    // ---- 语句 ----
    std::vector<Slot> parseStatementList();
    std::vector<Slot> parseBlock();
    std::vector<Slot> parseMethodBody();
    Slot parseStatement();
    Slot parseIdentStatement();
    Slot parseVarDecl();
    Slot parseConstDecl();
    Slot parseTypedVarDecl(const std::string& typeName);
    Slot parseTypedFuncDecl(const std::string& retType);
    Slot parseFuncDecl(const std::string& retType);
    Slot parseClassDecl();
    Slot parseClassMember();
    Slot parseMacroDecl();
    Slot parseIf();
    Slot parseLoop();
    Slot parseFor();
    Slot parseTry();
    Slot parseReturn();
    Slot parseThrow();
    Slot parseSwitch();

    // 【F-PARAMS】形参表解析（默认参数 / 可变参数）。
    //   mode：0=顶层函数 1=类方法 2=lambda 3=macro（只有 0/1 支持默认值与
    //         可变参数 —— lambda 的体是单个表达式、macro 的形参是编译期 AST
    //         值，两者都没有「运行期形参槽」可填，硬塞进去只会制造语义歧义）。
    enum ParamMode { kParamFunc = 0, kParamMethod, kParamLambda, kParamMacro };
    std::vector<Slot> parseParams(int mode = kParamFunc);
    // 【F-PARAMS】parseParams 产物的两段落地：mk 之前 prepend 前导填充到体，
    // mk 之后 finishParams 写影子字段并把默认值初值交给外层语句表。
    void prependParamPrologue(std::vector<Slot>* body);
    void finishParams(uint32_t nodeId, const std::vector<Slot>& params);

    // ---- 表达式 ----
    Slot parseExpression();
    Slot parseExpressionFromPrimary(Slot base);
    Slot parseLogical();
    // 【S1-BITOPS】位运算层级（由高到低：shift → 比较 → & → ^^ → |），
    // 与 grammar.py 的 precedence 表一一对应；运算在 AST 层降糖为 bit_* 调用。
    Slot parseBitOr();
    Slot parseBitXor();
    Slot parseBitAnd();
    Slot parseShift();
    Slot parseBitOrFrom(Slot base);
    Slot parseBitXorFrom(Slot base);
    Slot parseBitAndFrom(Slot base);
    Slot parseShiftFrom(Slot base);
    Slot parseRelFrom(Slot base);
    Slot parseLogicalFrom(Slot base);
    Slot bitopCall(const std::string& op, Slot lhs, Slot rhs);
    Slot parseRelational();
    Slot parseAdditive();
    Slot parseMultiplicative();
    Slot parsePower();
    Slot parsePrimary();
    Slot parsePostfix(Slot base);
    Slot parsePrimaryBase();
    // 【F-SUGAR】下标/切片后缀：base[idx] / base[a:b]（含省略边界）。
    // 切片脱糖为 str_slice 内建调用；普通下标沿用 ArrayIndex/Chain。
    Slot parseBracketSuffix(Slot base, uint32_t line);
    Slot sliceCall(Slot base, Slot start, Slot end, uint32_t line);
    bool parseExprListOpt(std::vector<Slot>* out);
    std::vector<Slot> parseDictEntries();

    const SourceFile& src_;
    Ast* ast_;
    Lexer lex_;
    Token cur_;
    Token prev_;
    // appendStmt 摊平的注入语句（见 appendStmt 注释）。
    std::vector<Slot> pendingStatements_;
    int syntheticCounter_ = 0;

    // 【F-PARAMS】parseParams 的产物（每次调用重置）：
    //   paramPrologue_  形参前导填充（`if (p == null) p = 默认值/[];`），由
    //                   调用方 prepend 到函数体最前面；
    //   paramInits_     默认值表达式求值（`var @dflt_N = expr;`）——**定义点
    //                   执行一次**，由调用方交给外层语句表（appendStmt）；
    //   paramRestIdx_   可变参数下标（-1 = 无）；
    //   paramRequired_  必填形参个数（arity 下限）。
    std::vector<Slot> paramPrologue_;
    std::vector<Slot> paramInits_;
    int paramRestIdx_ = -1;
    int paramRequired_ = 0;
};

}  // namespace qotc
