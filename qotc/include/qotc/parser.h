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

    // ---- 语句 ----
    std::vector<Slot> parseStatementList();
    std::vector<Slot> parseBlock();
    std::vector<Slot> parseMethodBody();
    Slot parseStatement();
    Slot parseIdentStatement();
    Slot parseVarDecl();
    Slot parseConstDecl();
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
    std::vector<Slot> parseParams();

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
    bool parseExprListOpt(std::vector<Slot>* out);
    std::vector<Slot> parseDictEntries();

    const SourceFile& src_;
    Ast* ast_;
    Lexer lex_;
    Token cur_;
    Token prev_;
};

}  // namespace qotc
