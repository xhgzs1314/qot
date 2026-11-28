#include "qotc/parser.h"

#include <cstring>

namespace qotc {

namespace {

bool isTypeKw(const std::string& s) {
    return s == "number_t" || s == "string_t" || s == "boolean_t" ||
           s == "array_t" || s == "any_t";
}

const char* opGrammarName(const std::string& op) {
    if (op == "=") return "EQUAL";
    if (op == "+") return "PLUS";
    if (op == "-") return "MINUS";
    if (op == "*") return "MULTIPLY";
    if (op == "/") return "DIVIDE";
    if (op == "%") return "MOD";
    if (op == "+=") return "PLUS_EQUAL";
    if (op == "-=") return "MINUS_EQUAL";
    if (op == "*=") return "MULTIPLY_EQUAL";
    if (op == "/=") return "DIVIDE_EQUAL";
    if (op == "%=") return "MOD_EQUAL";
    if (op == ">") return "GREATER";
    if (op == "<") return "LESS";
    if (op == ">=") return "GREATEREQ";
    if (op == "<=") return "LESSEQ";
    if (op == "==") return "EQUALS";
    if (op == "->") return "ARROW";
    if (op == "!=") return "NOTEQUAL";
    if (op == "&&") return "AND";
    if (op == "||") return "OR";
    if (op == "^") return "POW";
    if (op == "##") return "DCOLON";
    if (op == "?") return "QUESTION";
    if (op == "..") return "DOTDOT";
    if (op == "!") return "BANG";
    return nullptr;
}

const char* punctGrammarName(const std::string& p) {
    if (p == ";") return "SEMICOLON";
    if (p == ",") return "COMMA";
    if (p == "(") return "LPAREN";
    if (p == ")") return "RPAREN";
    if (p == "[") return "LBRACKET";
    if (p == "]") return "RBRACKET";
    if (p == "{") return "LBRACE";
    if (p == "}") return "RBRACE";
    return nullptr;
}

}  // namespace

Parser::Parser(const SourceFile& src, Ast* ast) : src_(src), ast_(ast), lex_(src) {}

void Parser::advance() {
    prev_ = cur_;
    try {
        cur_ = lex_.next();
    } catch (const LexError& e) {
        // 复刻 get_next_token 的包装：词法错误一律 [2000]
        // "词法分析错误: <原消息>"，且不带行号（line=0）。
        Diag d;
        d.code = 2000;
        d.level = Level::Error;
        d.message = "词法分析错误: " + e.diag.message;
        d.file = src_.path();
        d.line = 0;
        throw CompileError(std::move(d));
    }
}

bool Parser::isKw(const char* s) const {
    return cur_.type == Tok::Keyword && cur_.text == s;
}

bool Parser::isOp(const char* s) const {
    return cur_.type == Tok::Oper && cur_.text == s;
}

bool Parser::isPunct(const char* s) const {
    return cur_.type == Tok::Punct && cur_.text == s;
}

void Parser::expectKw(const char* s) {
    if (!isKw(s)) fail(cur_);
    advance();
}

void Parser::expectOp(const char* s) {
    if (!isOp(s)) fail(cur_);
    advance();
}

void Parser::expectPunct(const char* s) {
    if (!isPunct(s)) fail(cur_);
    advance();
}

std::string Parser::expectIdent() {
    if (cur_.type != Tok::Ident) fail(cur_);
    const std::string name = cur_.text;
    advance();
    return name;
}

std::string Parser::grammarTokenName(const Token& t) const {
    switch (t.type) {
        case Tok::Eof: return "EOF_TOKEN";
        case Tok::Annotation: return "ANNOTATION";
        case Tok::Number: return "NUMBER";
        case Tok::String:
        case Tok::Bytes: return "STRING";
        case Tok::Bool: return "BOOLEAN";
        case Tok::Null: return "NULL";
        case Tok::Ident: return "IDENTIFIER";
        case Tok::Keyword:
            if (t.text == "require") return "REQUIRE";
            {
                std::string up;
                for (char c : t.text) up.push_back((char)toupper((unsigned char)c));
                return up;
            }
        case Tok::Oper: {
            const char* n = opGrammarName(t.text);
            return n ? n : t.text;
        }
        case Tok::Punct: {
            const char* n = punctGrammarName(t.text);
            return n ? n : t.text;
        }
        case Tok::DictStart: return "DICT_START";
        case Tok::DictEnd: return "DICT_END";
        case Tok::Colon: return "COLON";
        case Tok::FuncRef: return "FUNCTION_REF";
        case Tok::DColon: return "DCOLON";
    }
    return "UNKNOWN";
}

std::string Parser::tokenValueText(const Token& t) const {
    switch (t.type) {
        case Tok::Number:
            if (t.isFloat) return pyReprDouble(t.fval);
            return t.intBig ? t.intText : pyReprInt(t.ival);
        case Tok::Null: return "None";
        case Tok::String:
        case Tok::Bytes:
        case Tok::Bool:
        case Tok::Ident:
        case Tok::Keyword:
        case Tok::Oper:
        case Tok::Punct:
        case Tok::Annotation:
        case Tok::DictStart:
        case Tok::DictEnd:
        case Tok::Colon:
        case Tok::FuncRef:
        case Tok::DColon:
            return t.text;
        case Tok::Eof: return "None";
    }
    return "";
}

void Parser::fail(const Token& t) {
    if (t.type == Tok::Eof) failEof();
    Diag d;
    d.code = 1000;
    d.level = Level::Error;
    d.file = src_.path();
    d.line = t.line;
    d.col = t.col;
    if (t.type == Tok::Keyword && t.text == "func") {
        d.message = "定义函数时必须指定返回数据类型";
    } else {
        std::string msg = "遇到意外的符号 '" + tokenValueText(t) + "' (类型: " +
                          grammarTokenName(t) + ")";
        if (t.type == Tok::Punct && t.text == ";") {
            msg += "，可能是多余的分号";
        } else if ((t.type == Tok::Colon) ||
                   (t.type == Tok::Punct && (t.text == "{" || t.text == "}"))) {
            msg += "，可能是括号或冒号不匹配";
        } else {
            msg += "，请检查语法或是否遗漏分号";
        }
        d.message = msg;
    }
    throw CompileError(std::move(d));
}

void Parser::failEof() {
    Diag d;
    d.code = 1000;
    d.level = Level::Error;
    d.file = src_.path();
    d.message = "意外的代码结束，可能存在未闭合的括号或块";
    throw CompileError(std::move(d));
}

Slot Parser::mk(NodeKind k, uint32_t line) {
    return Slot::ofNode(ast_->add(k, line));
}

Slot Parser::mk(NodeKind k, uint32_t line, std::initializer_list<Slot> fields) {
    const uint32_t id = ast_->add(k, line);
    int i = 0;
    for (const Slot& s : fields) {
        if (i >= 6) break;
        ast_->set(id, i++, s);
    }
    return Slot::ofNode(id);
}

Slot Parser::strSlot(const std::string& s) { return Slot::ofStr(ast_->intern(s)); }

Slot Parser::listSlot(std::vector<Slot> items) {
    return Slot::ofList(ast_->list(std::move(items)));
}

// ---------------------------------------------------------------- 程序/语句
uint32_t Parser::parseProgram() {
    advance();
    std::vector<Slot> stmts;
    while (!isEof()) stmts.push_back(parseStatement());
    if (stmts.empty()) failEof();  // 只有注释/空白的文件（与 PLY 的 p_error(None) 一致）
    const Slot list = listSlot(std::move(stmts));
    const Slot root = mk(NodeKind::Start, 0, {list});
    ast_->root = root.idx;
    return root.idx;
}

std::vector<Slot> Parser::parseStatementList() {
    std::vector<Slot> out;
    out.push_back(parseStatement());
    while (!isPunct("}") && !isEof()) out.push_back(parseStatement());
    return out;
}

std::vector<Slot> Parser::parseBlock() {
    expectPunct("{");
    std::vector<Slot> body = parseStatementList();
    expectPunct("}");
    return body;
}

std::vector<Slot> Parser::parseMethodBody() {
    expectPunct("{");
    std::vector<Slot> body;
    while (!isPunct("}") && !isEof()) body.push_back(parseStatement());
    expectPunct("}");
    return body;
}

Slot Parser::parseStatement() {
    const Token t = cur_;
    if (t.type == Tok::Annotation) {
        advance();
        return mk(NodeKind::Annotation, t.line, {strSlot(t.text)});
    }
    if (t.type == Tok::Keyword) {
        const std::string& k = t.text;
        if (k == "require") {
            advance();
            if (cur_.type != Tok::String) fail(cur_);
            const std::string lib = cur_.text;
            advance();
            expectPunct(";");
            return mk(NodeKind::RequireStatement, t.line, {strSlot(lib)});
        }
        if (k == "var") return parseVarDecl();
        if (k == "const") return parseConstDecl();
        if (isTypeKw(k)) {
            advance();
            if (!isKw("func")) fail(cur_);
            return parseFuncDecl(k);
        }
        if (k == "class") return parseClassDecl();
        if (k == "macro") return parseMacroDecl();
        if (k == "if") return parseIf();
        if (k == "loop") return parseLoop();
        if (k == "for") return parseFor();
        if (k == "try") return parseTry();
        if (k == "throw") return parseThrow();
        if (k == "return") return parseReturn();
        if (k == "stop") {
            advance();
            expectPunct(";");
            return mk(NodeKind::StopStatement, t.line);
        }
        if (k == "continue") {
            advance();
            expectPunct(";");
            return mk(NodeKind::ContinueStatement, t.line);
        }
        if (k == "func") {
            // 语句位没有 lambda 规则：PLY 会先 shift FUNC（进 primary 的
            // lambda 候选状态），随后在下一个 token 处报错。这里同样消费
            // func 再报错，错误位置与 p_error 一致。
            advance();
            fail(cur_);
        }
        fail(t);
    }
    if (t.type == Tok::Ident) return parseIdentStatement();
    fail(t);
}

Slot Parser::parseVarDecl() {
    const Token kw = cur_;  // var
    advance();
    const std::string name = expectIdent();
    if (isOp("=")) {
        advance();
        Slot value = parseExpression();
        expectPunct(";");
        return mk(NodeKind::VarDeclaration, kw.line, {strSlot(name), value});
    }
    expectPunct(";");
    Slot none = mk(NodeKind::Literal, kw.line, {Slot::null()});
    return mk(NodeKind::VarDeclaration, kw.line, {strSlot(name), none});
}

Slot Parser::parseConstDecl() {
    const Token kw = cur_;  // const
    advance();
    const std::string name = expectIdent();
    expectOp("=");
    Slot value = parseExpression();
    expectPunct(";");
    return mk(NodeKind::ConstDeclaration, kw.line, {strSlot(name), value});
}

Slot Parser::parseFuncDecl(const std::string& retType) {
    expectKw("func");
    const std::string name = expectIdent();
    expectPunct("(");
    std::vector<Slot> params = parseParams();
    expectPunct(")");
    std::vector<Slot> body = parseBlock();
    // 行号 0：p[1] 是 type_specifier（非终结符），PLY 不传播。
    return mk(NodeKind::FuncDeclaration, 0,
              {strSlot(retType), strSlot(name), listSlot(std::move(params)),
               listSlot(std::move(body))});
}

std::vector<Slot> Parser::parseParams() {
    std::vector<Slot> out;
    if (isPunct(")")) return out;
    out.push_back(strSlot(expectIdent()));
    while (isPunct(",")) {
        advance();
        out.push_back(strSlot(expectIdent()));
    }
    return out;
}

Slot Parser::parseClassDecl() {
    const Token kw = cur_;  // class
    advance();
    const std::string name = expectIdent();
    expectPunct("{");
    std::vector<Slot> members;
    while (!isPunct("}") && !isEof()) members.push_back(parseClassMember());
    expectPunct("}");
    return mk(NodeKind::ClassDeclaration, kw.line,
              {strSlot(name), listSlot(std::move(members))});
}

Slot Parser::parseClassMember() {
    const Token t = cur_;
    // var IDENT [= expr] ;
    if (isKw("var")) {
        advance();
        const std::string name = expectIdent();
        if (isOp("=")) {
            advance();
            Slot init = parseExpression();
            expectPunct(";");
            return mk(NodeKind::Field, t.line, {strSlot(name), init});
        }
        expectPunct(";");
        return mk(NodeKind::Field, t.line, {strSlot(name), Slot::null()});
    }
    // [type] func IDENT ( params ) { [stmts] }
    std::string retType;
    bool hasType = false;
    if (cur_.type == Tok::Keyword && isTypeKw(cur_.text)) {
        retType = cur_.text;
        hasType = true;
        advance();
    }
    if (!isKw("func")) fail(cur_);
    const Token funcTok = cur_;
    advance();
    const std::string name = expectIdent();
    expectPunct("(");
    std::vector<Slot> params = parseParams();
    expectPunct(")");
    std::vector<Slot> body = parseMethodBody();
    if (!hasType) retType = "any_t";
    // 行号：有类型 → 0（p[1] 是非终结符 type_specifier）；
    //       省类型 → FUNC token 行号（p[1] 是终止符）。实测两态都如此。
    const uint32_t line = hasType ? 0 : funcTok.line;
    return mk(NodeKind::Method, line,
              {strSlot(retType), strSlot(name), listSlot(std::move(params)),
               listSlot(std::move(body))});
}

Slot Parser::parseMacroDecl() {
    const Token kw = cur_;  // macro
    advance();
    const std::string name = expectIdent();
    expectPunct("(");
    std::vector<Slot> params = parseParams();
    expectPunct(")");
    std::vector<Slot> body = parseBlock();
    return mk(NodeKind::MacroDeclaration, kw.line,
              {strSlot(name), listSlot(std::move(params)), listSlot(std::move(body))});
}

Slot Parser::parseIf() {
    const Token kw = cur_;  // if
    advance();
    expectPunct("(");
    Slot cond = parseExpression();
    expectPunct(")");
    std::vector<Slot> thenBody = parseBlock();
    std::vector<Slot> eifs;
    bool hasEif = false;
    while (isKw("eif")) {
        const Token et = cur_;
        advance();
        expectPunct("(");
        Slot ec = parseExpression();
        expectPunct(")");
        std::vector<Slot> eb = parseBlock();
        eifs.push_back(
            mk(NodeKind::EifClause, et.line, {ec, listSlot(std::move(eb))}));
        hasEif = true;
    }
    Slot eifSlot = hasEif ? listSlot(std::move(eifs)) : Slot::null();
    Slot elseSlot = Slot::null();
    if (isKw("else")) {
        const Token et = cur_;
        advance();
        std::vector<Slot> eb = parseBlock();
        elseSlot = mk(NodeKind::ElseClause, et.line, {listSlot(std::move(eb))});
    }
    return mk(NodeKind::IfStatement, kw.line,
              {cond, listSlot(std::move(thenBody)), eifSlot, elseSlot});
}

Slot Parser::parseLoop() {
    const Token kw = cur_;  // loop
    advance();
    expectPunct("(");
    Slot cond = parseExpression();
    expectPunct(")");
    std::vector<Slot> body = parseBlock();
    return mk(NodeKind::WhileStatement, kw.line,
              {cond, listSlot(std::move(body))});
}

Slot Parser::parseFor() {
    const Token kw = cur_;  // for
    advance();
    expectPunct("(");
    const std::string var = expectIdent();
    expectKw("in");
    Slot iter = parseExpression();
    if (isOp("..")) {
        advance();
        Slot end = parseExpression();
        Slot step = Slot::null();
        if (isKw("by")) {
            advance();
            step = parseExpression();
        }
        iter = mk(NodeKind::RangeExpr, kw.line, {iter, end, step});
    } else if (isKw("by")) {
        advance();
        Slot step = parseExpression();
        iter = mk(NodeKind::SteppedExpr, kw.line, {iter, step});
    }
    expectPunct(")");
    std::vector<Slot> body = parseBlock();
    return mk(NodeKind::ForStatement, kw.line,
              {strSlot(var), iter, listSlot(std::move(body))});
}

Slot Parser::parseTry() {
    const Token kw = cur_;  // try
    advance();
    std::vector<Slot> body = parseBlock();
    expectKw("catch");
    Slot catchVar = Slot::null();
    if (isPunct("(")) {
        advance();
        const std::string name = expectIdent();
        expectPunct(")");
        catchVar = strSlot(name);
    }
    std::vector<Slot> cbody = parseBlock();
    return mk(NodeKind::TryStatement, kw.line,
              {listSlot(std::move(body)), catchVar, listSlot(std::move(cbody))});
}

Slot Parser::parseThrow() {
    const Token kw = cur_;  // throw
    advance();
    Slot e = parseExpression();
    expectPunct(";");
    return mk(NodeKind::ThrowStatement, kw.line, {e});
}

Slot Parser::parseReturn() {
    const Token kw = cur_;  // return
    advance();
    if (isPunct(";")) {
        advance();
        return mk(NodeKind::ReturnStatement, kw.line, {Slot::null()});
    }
    Slot e = parseExpression();
    expectPunct(";");
    return mk(NodeKind::ReturnStatement, kw.line, {e});
}

// 标识符引导的语句：赋值族 / 调用语句 / 宏块。
Slot Parser::parseIdentStatement() {
    const Token first = cur_;
    Slot lhs = parsePrimary();
    const Node& ln = ast_->nodeAt(lhs.idx);

    const bool isCompound = isOp("+=") || isOp("-=") || isOp("*=") || isOp("/=") ||
                            isOp("%=");
    if (isOp("=") || isCompound) {
        const std::string op = cur_.text;
        const Token opTok = cur_;
        advance();

        // a = [..]; / a = &<..>&; 的语句级特例（仅 identifier 左值）。
        if (op == "=" && ln.kind == NodeKind::Identifier) {
            const std::string name = ast_->strAt(ln.f[0].idx);
            if (isPunct("[")) {
                const Token lb = cur_;
                advance();
                std::vector<Slot> elems;
                const bool nonEmpty = parseExprListOpt(&elems);
                expectPunct("]");
                if (isPunct(";")) {
                    advance();
                    Slot elemsSlot = nonEmpty ? listSlot(std::move(elems)) : Slot::null();
                    return mk(NodeKind::ArrayDeclaration, first.line,
                              {strSlot(name), elemsSlot});
                }
                // 非声明：作为 array 表达式继续（`a = [1,2] + x;`）。
                Slot arr = mk(NodeKind::Array, lb.line,
                              {nonEmpty ? listSlot(std::move(elems)) : Slot::null()});
                Slot rhs = parseExpressionFromPrimary(arr);
                expectPunct(";");
                return mk(NodeKind::Assignment, first.line, {strSlot(name), rhs});
            }
            if (isDictStart()) {
                advance();
                std::vector<Slot> entries = parseDictEntries();
                if (!isDictEnd()) fail(cur_);
                advance();
                if (isPunct(";")) {
                    advance();
                    return mk(NodeKind::DictDeclaration, first.line,
                              {strSlot(name), listSlot(std::move(entries))});
                }
                fail(cur_);  // 与实测一致：`&<...>& + x` 在 '+' 处报错
            }
        }

        if (ln.kind == NodeKind::Identifier) {
            const std::string name = ast_->strAt(ln.f[0].idx);
            Slot rhs = parseExpression();
            expectPunct(";");
            if (op == "=") {
                return mk(NodeKind::Assignment, first.line, {strSlot(name), rhs});
            }
            const char opChar = op[0];
            char opBuf[2] = {opChar, '\0'};
            Slot left = mk(NodeKind::Identifier, first.line, {strSlot(name)});
            Slot bin = mk(NodeKind::BinaryOp, first.line,
                          {strSlot(std::string(opBuf)), left, rhs});
            return mk(NodeKind::Assignment, first.line, {strSlot(name), bin});
        }
        if (ln.kind == NodeKind::ArrayIndex || ln.kind == NodeKind::ArrayIndexChain) {
            if (op != "=") fail(opTok);
            Slot rhs = parseExpression();
            expectPunct(";");
            return mk(NodeKind::ArrayAssignment, 0, {lhs, rhs});
        }
        if (ln.kind == NodeKind::FieldAccess) {
            Slot obj = ln.f[0];
            Slot member = ln.f[1];
            Slot rhs = parseExpression();
            expectPunct(";");
            if (op == "=") {
                return mk(NodeKind::FieldAssignment, 0, {obj, member, rhs});
            }
            const char opChar = op[0];
            char opBuf[2] = {opChar, '\0'};
            Slot bin = mk(NodeKind::BinaryOp, 0,
                          {strSlot(std::string(opBuf)), lhs, rhs});
            return mk(NodeKind::FieldAssignment, 0, {obj, member, bin});
        }
        fail(opTok);
    }

    if (isPunct(";")) {
        advance();
        switch (ln.kind) {
            case NodeKind::FunctionCall:
                return mk(NodeKind::FunctionCallStatement, 0, {lhs});
            case NodeKind::MethodCall:
                return mk(NodeKind::MethodCallStatement, 0, {lhs});
            case NodeKind::StaticMethodCall:
                return mk(NodeKind::StaticMethodCallStatement, 0, {lhs});
            case NodeKind::MacroCall:
                // 语句位内嵌的 macro_call 是 4 元组（无行号）：重建一个
                // line=0 的节点，而不是复用表达式位的 5 元组。
                return mk(NodeKind::MacroCallStatement, first.line,
                          {mk(NodeKind::MacroCall, 0,
                              {ln.f[0], ln.f[1], ln.f[2]})});
            default:
                fail(prev_);  // 在 ';' 处报错（与 PLY 的 p_error 位置一致）
        }
    }

    if (isPunct("{")) {
        // 宏块形态：name!(args) { stmts }（内嵌 macro_call 无行号）
        if (ln.kind != NodeKind::MacroCall || ln.f[2].tag != Slot::Tag::Null) {
            fail(cur_);
        }
        std::vector<Slot> block = parseBlock();
        Slot mc = mk(NodeKind::MacroCall, 0,
                     {ln.f[0], ln.f[1], listSlot(std::move(block))});
        return mk(NodeKind::MacroCallStatement, first.line, {mc});
    }

    fail(cur_);
}

// ---------------------------------------------------------------- 表达式
Slot Parser::parseExpression() { return parseExpressionFromPrimary(parsePrimary()); }

Slot Parser::parseExpressionFromPrimary(Slot base) {
    // power（右结合）：base 已经是 primary，这里补 `^` 后缀。
    if (isOp("^")) {
        advance();
        Slot rhs = parsePower();
        base = mk(NodeKind::BinaryOp, 0, {strSlot("^"), base, rhs});
    }
    // multiplicative
    while (isOp("*") || isOp("/") || isOp("%")) {
        const std::string op = cur_.text;
        advance();
        Slot rhs = parsePower();
        base = mk(NodeKind::BinaryOp, 0, {strSlot(op), base, rhs});
    }
    // additive
    while (isOp("+") || isOp("-")) {
        const std::string op = cur_.text;
        advance();
        Slot rhs = parseMultiplicative();
        base = mk(NodeKind::BinaryOp, 0, {strSlot(op), base, rhs});
    }
    // 【S1-BITOPS】层级（高→低）：移位 → 比较 → & → ^^ → | → &&/||
    base = parseShiftFrom(base);
    base = parseRelFrom(base);
    base = parseBitAndFrom(base);
    base = parseBitXorFrom(base);
    base = parseBitOrFrom(base);
    base = parseLogicalFrom(base);
    // ternary（右结合）
    if (isOp("?")) {
        advance();
        Slot thenE = parseExpression();
        if (!isColon()) fail(cur_);
        advance();
        Slot elseE = parseExpression();
        return mk(NodeKind::TernaryExpr, 0, {base, thenE, elseE});
    }
    return base;
}

// 【S1-BITOPS】位运算降糖：`a & b` → `bit_and(a, b)` 调用节点。
// 与 grammar.py 的 `_bitop_desugar` 逐字同构（cmp_ast 是对拍闸门）。
Slot Parser::bitopCall(const std::string& op, Slot lhs, Slot rhs) {
    const char* fn = (op == "&")     ? "bit_and"
                     : (op == "|")   ? "bit_or"
                     : (op == "^^")  ? "bit_xor"
                     : (op == "<<")  ? "bit_shl"
                                     : "bit_shr";
    std::vector<Slot> args{lhs, rhs};
    return mk(NodeKind::FunctionCall, 0, {strSlot(fn), listSlot(std::move(args))});
}

Slot Parser::parseShiftFrom(Slot base) {
    while (isOp("<<") || isOp(">>")) {
        const std::string op = cur_.text;
        advance();
        base = bitopCall(op, base, parseAdditive());
    }
    return base;
}

Slot Parser::parseShift() { return parseShiftFrom(parseAdditive()); }

Slot Parser::parseRelFrom(Slot base) {
    while (isOp(">") || isOp("<") || isOp(">=") || isOp("<=") || isOp("==") ||
           isOp("!=")) {
        const std::string op = cur_.text;
        advance();
        base = mk(NodeKind::BinaryOp, 0, {strSlot(op), base, parseShift()});
    }
    return base;
}

Slot Parser::parseRelational() { return parseRelFrom(parseShift()); }

Slot Parser::parseBitAndFrom(Slot base) {
    while (isOp("&")) {
        const std::string op = cur_.text;
        advance();
        base = bitopCall(op, base, parseRelational());
    }
    return base;
}

Slot Parser::parseBitAnd() { return parseBitAndFrom(parseRelational()); }

Slot Parser::parseBitXorFrom(Slot base) {
    while (isOp("^^")) {
        const std::string op = cur_.text;
        advance();
        base = bitopCall(op, base, parseBitAnd());
    }
    return base;
}

Slot Parser::parseBitXor() { return parseBitXorFrom(parseBitAnd()); }

Slot Parser::parseBitOrFrom(Slot base) {
    while (isOp("|")) {
        const std::string op = cur_.text;
        advance();
        base = bitopCall(op, base, parseBitXor());
    }
    return base;
}

Slot Parser::parseBitOr() { return parseBitOrFrom(parseBitXor()); }

Slot Parser::parseLogicalFrom(Slot base) {
    while (isOp("&&") || isOp("||")) {
        const std::string op = cur_.text;
        advance();
        base = mk(NodeKind::BinaryOp, 0, {strSlot(op), base, parseBitOr()});
    }
    return base;
}

Slot Parser::parseLogical() { return parseLogicalFrom(parseBitOr()); }

Slot Parser::parseAdditive() {
    Slot base = parseMultiplicative();
    while (isOp("+") || isOp("-")) {
        const std::string op = cur_.text;
        advance();
        Slot rhs = parseMultiplicative();
        base = mk(NodeKind::BinaryOp, 0, {strSlot(op), base, rhs});
    }
    return base;
}

Slot Parser::parseMultiplicative() {
    Slot base = parsePower();
    while (isOp("*") || isOp("/") || isOp("%")) {
        const std::string op = cur_.text;
        advance();
        Slot rhs = parsePower();
        base = mk(NodeKind::BinaryOp, 0, {strSlot(op), base, rhs});
    }
    return base;
}

Slot Parser::parsePower() {
    Slot base = parsePrimary();
    if (isOp("^")) {  // 右结合
        advance();
        Slot rhs = parsePower();
        return mk(NodeKind::BinaryOp, 0, {strSlot("^"), base, rhs});
    }
    return base;
}

Slot Parser::parsePrimary() {
    // 一元前缀是 primary_expression 的一部分（实测 `-2 ^ 2` == `(-2)^2`，
    // 且 `2 * -3` / `2 ^ -3` 都合法）。
    if (isOp("-")) {
        const Token t = cur_;
        advance();
        Slot e = parsePrimary();
        return mk(NodeKind::UnaryOp, t.line, {strSlot("UMINUS"), e});
    }
    if (isOp("!")) {
        const Token t = cur_;
        advance();
        Slot e = parsePrimary();
        return mk(NodeKind::UnaryOp, t.line, {strSlot("NOT"), e});
    }
    if (isOp("~")) {
        // 【S1-BITOPS】按位取反：与 grammar.py 同形（降糖为 bit_not 调用）
        const Token t = cur_;
        advance();
        Slot e = parsePrimary();
        std::vector<Slot> args{e};
        return mk(NodeKind::FunctionCall, t.line,
                  {strSlot("bit_not"), listSlot(std::move(args))});
    }
    return parsePostfix(parsePrimaryBase());
}

Slot Parser::parsePostfix(Slot base) {
    for (;;) {
        if (!isOp("->")) break;
        advance();
        const std::string member = expectIdent();
        if (isPunct("(")) {
            advance();
            std::vector<Slot> args;
            const bool nonEmpty = parseExprListOpt(&args);
            expectPunct(")");
            base = mk(NodeKind::MethodCall, 0,
                      {base, strSlot(member),
                       nonEmpty ? listSlot(std::move(args)) : Slot::null()});
        } else {
            base = mk(NodeKind::FieldAccess, 0, {base, strSlot(member)});
        }
    }
    return base;
}

Slot Parser::parsePrimaryBase() {
    const Token t = cur_;
    switch (t.type) {
        case Tok::Number:
            advance();
            if (t.isFloat) {
                return mk(NodeKind::Literal, t.line, {Slot::ofFloat(t.fval)});
            }
            if (t.intBig) {
                return mk(NodeKind::Literal, t.line,
                          {Slot::ofBigInt(ast_->intern(t.intText))});
            }
            return mk(NodeKind::Literal, t.line, {Slot::ofInt(t.ival)});
        case Tok::String:
            advance();
            return mk(NodeKind::Literal, t.line, {Slot::ofStr(ast_->intern(t.text))});
        case Tok::Bytes:
            advance();
            return mk(NodeKind::Literal, t.line,
                      {Slot::ofBytes(ast_->intern(t.text))});
        case Tok::Bool:
            advance();
            return mk(NodeKind::Literal, t.line,
                      {Slot::ofBool(t.text == "true")});
        case Tok::Null:
            advance();
            return mk(NodeKind::Literal, t.line, {Slot::null()});
        case Tok::Punct:
            if (t.text == "(") {
                advance();
                Slot e = parseExpression();
                expectPunct(")");
                return mk(NodeKind::Parenthesized, t.line, {e});
            }
            if (t.text == "[") {
                advance();
                std::vector<Slot> elems;
                const bool nonEmpty = parseExprListOpt(&elems);
                expectPunct("]");
                return mk(NodeKind::Array, t.line,
                          {nonEmpty ? listSlot(std::move(elems)) : Slot::null()});
            }
            fail(t);
        case Tok::Keyword:
            // lambda：FUNC LPAREN parameter_list_opt RPAREN ARROW expression
            if (t.text == "func") {
                advance();
                expectPunct("(");
                std::vector<Slot> params = parseParams();
                expectPunct(")");
                expectOp("->");
                Slot body = parseExpression();
                return mk(NodeKind::LambdaExpr, t.line,
                          {listSlot(std::move(params)), body});
            }
            fail(t);
        case Tok::DictStart: {
            // expression : DICT_START dict_entry_list_opt DICT_END
            advance();
            std::vector<Slot> entries = parseDictEntries();
            if (!isDictEnd()) fail(cur_);
            advance();
            return mk(NodeKind::Dict, t.line, {listSlot(std::move(entries))});
        }
        case Tok::FuncRef: {
            advance();
            const std::string name = expectIdent();
            expectPunct("(");
            std::vector<Slot> args;
            const bool nonEmpty = parseExprListOpt(&args);
            expectPunct(")");
            return mk(NodeKind::FunctionRef, t.line,
                      {strSlot(name),
                       nonEmpty ? listSlot(std::move(args)) : Slot::null()});
        }
        case Tok::Ident: {
            const std::string name = t.text;
            advance();
            if (isOp("!")) {
                advance();
                expectPunct("(");
                std::vector<Slot> args;
                const bool nonEmpty = parseExprListOpt(&args);
                expectPunct(")");
                return mk(NodeKind::MacroCall, t.line,
                          {strSlot(name),
                           nonEmpty ? listSlot(std::move(args)) : Slot::null(),
                           Slot::null()});
            }
            if (isPunct("(")) {
                advance();
                std::vector<Slot> args;
                const bool nonEmpty = parseExprListOpt(&args);
                expectPunct(")");
                return mk(NodeKind::FunctionCall, t.line,
                          {strSlot(name),
                           nonEmpty ? listSlot(std::move(args)) : Slot::null()});
            }
            if (isPunct("[")) {
                advance();
                Slot idx = parseExpression();
                expectPunct("]");
                Slot base = mk(NodeKind::ArrayIndex, t.line, {strSlot(name), idx});
                while (isPunct("[")) {
                    advance();
                    Slot i2 = parseExpression();
                    expectPunct("]");
                    base = mk(NodeKind::ArrayIndexChain, 0, {base, i2});
                }
                return base;
            }
            if (cur_.type == Tok::DColon) {
                advance();
                const std::string mname = expectIdent();
                expectPunct("(");
                std::vector<Slot> args;
                const bool nonEmpty = parseExprListOpt(&args);
                expectPunct(")");
                Slot mod = mk(NodeKind::Identifier, t.line, {strSlot(name)});
                return mk(NodeKind::StaticMethodCall, t.line,
                          {mod, strSlot(mname),
                           nonEmpty ? listSlot(std::move(args)) : Slot::null()});
            }
            return mk(NodeKind::Identifier, t.line, {strSlot(name)});
        }
        default:
            fail(t);
    }
}

bool Parser::parseExprListOpt(std::vector<Slot>* out) {
    out->clear();
    if (isPunct(")") || isPunct("]") || isPunct("}")) return false;
    out->push_back(parseExpression());
    while (isPunct(",")) {
        advance();
        out->push_back(parseExpression());
    }
    return true;
}

std::vector<Slot> Parser::parseDictEntries() {
    std::vector<Slot> out;
    if (isDictEnd()) return out;
    for (;;) {
        Slot k = parseExpression();
        if (!isColon()) fail(cur_);
        advance();
        Slot v = parseExpression();
        out.push_back(mk(NodeKind::DictEntry, 0, {k, v}));
        if (isPunct(",")) {
            advance();
            continue;
        }
        break;
    }
    return out;
}

}  // namespace qotc
