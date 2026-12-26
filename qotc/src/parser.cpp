#include "qotc/parser.h"

#include <cstring>

#include "qotc/native_types.h"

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

bool isAmbiguousNativeKw(const std::string& s) {
    // 这些词既是可鉴符类型，也是既有 QOT 语料里的合法标识符/内建名
    // （如 `var arr = ...`、`str(x)`）。按「声明位才当类型」处理。
    return s == "str" || s == "arr" || s == "dict" || s == "any" ||
           s == "bool" || s == "ptr";
}

std::string Parser::expectIdent() {
    if (cur_.type != Tok::Ident &&
        !(cur_.type == Tok::Keyword && isAmbiguousNativeKw(cur_.text))) {
        fail(cur_);
    }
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
std::string Parser::freshSynthetic(const char* tag) {
    // 合成名以 '@' 开头：bytecode 的 varOperand 只把 "__" 前缀当局部约定
    // （见 bytecode.cpp），'@' 前缀因此在函数体内也解析为**全局**槽 —— 默认
    // 参数初值必须对任何调用点（含方法/闭包）可见，这是刻意的。
    syntheticCounter_++;
    return std::string("@") + tag + "_" + std::to_string(syntheticCounter_);
}

void Parser::appendStmt(std::vector<Slot>* out, const Slot& s) {
    if (!pendingStatements_.empty()) {
        for (const Slot& p : pendingStatements_) out->push_back(p);
        pendingStatements_.clear();
    }
    out->push_back(s);
}

uint32_t Parser::parseProgram() {
    advance();
    std::vector<Slot> stmts;
    while (!isEof()) appendStmt(&stmts, parseStatement());
    if (stmts.empty()) failEof();  // 只有注释/空白的文件（与 PLY 的 p_error(None) 一致）
    const Slot list = listSlot(std::move(stmts));
    const Slot root = mk(NodeKind::Start, 0, {list});
    ast_->root = root.idx;
    return root.idx;
}

std::vector<Slot> Parser::parseStatementList() {
    std::vector<Slot> out;
    appendStmt(&out, parseStatement());
    while (!isPunct("}") && !isEof()) appendStmt(&out, parseStatement());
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
    while (!isPunct("}") && !isEof()) appendStmt(&body, parseStatement());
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
        if (isNativeTypeKeyword(k) && !isPunct("(")) {
            advance();
            if (isKw("func")) return parseTypedFuncDecl(k);
            return parseTypedVarDecl(k);
        }
        if (isTypeKw(k)) {
            advance();
            if (!isKw("func")) fail(cur_);
            return parseFuncDecl(k);
        }
        if (k == "class") return parseClassDecl();
        if (k == "macro") return parseMacroDecl();
        if (k == "if") return parseIf();
        if (k == "switch") return parseSwitch();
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
    if (t.type == Tok::Ident ||
        (t.type == Tok::Keyword && isAmbiguousNativeKw(t.text))) {
        return parseIdentStatement();
    }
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

Slot Parser::parseTypedVarDecl(const std::string& typeName) {
    // 类型关键字已被 parseStatement 消费；这里保留 token 行号用于诊断。
    const uint32_t line = prev_.line;
    const std::string name = expectIdent();
    Slot value;
    if (isOp("=")) {
        advance();
        value = parseExpression();
    } else {
        value = mk(NodeKind::Literal, line, {Slot::null()});
    }
    expectPunct(";");
    return mk(NodeKind::TypedVarDeclaration, line,
              {strSlot(typeName), strSlot(name), value});
}

Slot Parser::parseTypedFuncDecl(const std::string& retType) {
    // 与 parseFuncDecl 同形；当前阶段形参允许「类型 + 名字」，也允许老式
    // 无类型名（视为 any → 动态边界）。
    expectKw("func");
    const std::string name = expectIdent();
    expectPunct("(");
    std::vector<Slot> params;
    std::vector<Slot> paramTypes;
    if (!isPunct(")")) {
        for (;;) {
            std::string ptype = "any";
            if (cur_.type == Tok::Keyword) {
                const NativeType nt = nativeTypeFromKeyword(cur_.text);
                if (nt != NativeType::None) {
                    ptype = cur_.text;
                    advance();
                }
            }
            const std::string pname = expectIdent();
            paramTypes.push_back(strSlot(ptype));
            params.push_back(strSlot(pname));
            if (!isPunct(",")) break;
            advance();
        }
    }
    expectPunct(")");
    std::vector<Slot> body = parseBlock();
    Slot node = mk(NodeKind::TypedFuncDeclaration, 0,
                   {strSlot(retType), strSlot(name), listSlot(paramTypes),
                    listSlot(params), Slot::null(), listSlot(std::move(body))});
    return node;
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

void Parser::prependParamPrologue(std::vector<Slot>* body) {
    if (paramPrologue_.empty()) return;
    std::vector<Slot> nb;
    nb.reserve(paramPrologue_.size() + body->size());
    for (const Slot& s : paramPrologue_) nb.push_back(s);
    for (const Slot& s : *body) nb.push_back(s);
    *body = std::move(nb);
}

void Parser::finishParams(uint32_t nodeId, const std::vector<Slot>& params) {
    const int nParams = (int)params.size();
    const bool hasSugar = paramRestIdx_ >= 0 || paramRequired_ < nParams;
    if (hasSugar && nodeId != UINT32_MAX) {
        ast_->setShadow(nodeId, 4, Slot::ofInt(paramRestIdx_));
        ast_->setShadow(nodeId, 5, Slot::ofInt(paramRequired_));
    }
    // 默认值初值：**定义点求值一次**。摊平到外层语句表（appendStmt 在该
    // 声明语句之前插入），因此方法与嵌套函数共用同一条路径。
    if (!paramInits_.empty()) {
        pendingStatements_.insert(pendingStatements_.end(), paramInits_.begin(),
                                  paramInits_.end());
    }
    paramPrologue_.clear();
    paramInits_.clear();
    paramRestIdx_ = -1;
    paramRequired_ = 0;
}

Slot Parser::parseFuncDecl(const std::string& retType) {
    expectKw("func");
    const std::string name = expectIdent();
    expectPunct("(");
    std::vector<Slot> params = parseParams(kParamFunc);
    expectPunct(")");
    std::vector<Slot> body = parseBlock();
    prependParamPrologue(&body);
    // 行号 0：p[1] 是 type_specifier（非终结符），PLY 不传播。
    Slot node = mk(NodeKind::FuncDeclaration, 0,
                   {strSlot(retType), strSlot(name), listSlot(params),
                    listSlot(std::move(body))});
    finishParams(node.idx, params);
    return node;
}

std::vector<Slot> Parser::parseParams(int mode) {
    paramPrologue_.clear();
    paramInits_.clear();
    paramRestIdx_ = -1;
    paramRequired_ = 0;
    std::vector<Slot> out;
    if (isPunct(")")) return out;

    const bool allowSugar = (mode == kParamFunc || mode == kParamMethod);
    auto bad = [&](const std::string& msg, uint32_t line) {
        Diag d;
        d.code = 1000;
        d.level = Level::Error;
        d.file = src_.path();
        d.line = line;
        d.message = msg;
        throw CompileError(std::move(d));
    };
    auto identSlot = [&](const std::string& name, uint32_t line) {
        return mk(NodeKind::Identifier, line, {strSlot(name)});
    };
    // `if (name == null) { name = <value>; }`
    auto eqNullGuard = [&](const std::string& name, Slot value, uint32_t line) {
        Slot cond = mk(NodeKind::BinaryOp, line,
                       {strSlot("=="), identSlot(name, line),
                        mk(NodeKind::Literal, line, {Slot::null()})});
        Slot assign = mk(NodeKind::Assignment, line, {strSlot(name), value});
        return mk(NodeKind::IfStatement, line,
                  {cond, listSlot({assign}), Slot::null(), Slot::null()});
    };

    int firstDefault = -1;
    bool seenRest = false;
    for (;;) {
        const uint32_t line = cur_.line;
        // 前缀省略号 `...rest`：词法层是 OPERATOR("..") + PUNCTUATOR(".")。
        bool rest = false;
        if (isOp("..")) {
            advance();
            if (!isPunct(".")) fail(cur_);
            advance();
            rest = true;
            if (!allowSugar) bad("该形态的形参表不支持可变参数（只有顶层函数与类方法支持）",
                                 line);
            if (seenRest) bad("形参表里只允许一个可变参数（且必须最后）", line);
        }
        const std::string name = expectIdent();
        uint32_t nameLine = line;
        Slot def = Slot::null();
        if (!rest && isOp("=")) {
            advance();
            if (!allowSugar) {
                bad(std::string("该形态的形参表不支持默认值（") +
                        (mode == kParamLambda ? "lambda" : "macro") +
                        " 形参没有运行期槽位）",
                    line);
            }
            def = parseExpression();
        }
        // 后缀省略号 `rest...`
        if (!rest && isOp("..")) {
            advance();
            if (!isPunct(".")) fail(cur_);
            advance();
            rest = true;
            if (!allowSugar) bad("该形态的形参表不支持可变参数（只有顶层函数与类方法支持）",
                                 line);
        }
        if (rest) {
            if (def.tag != Slot::Tag::Null) bad("可变参数不能同时带默认值", line);
            if (seenRest) bad("形参表里只允许一个可变参数（且必须最后）", line);
            seenRest = true;
            paramRestIdx_ = (int)out.size();
            out.push_back(strSlot(name));
            paramPrologue_.push_back(
                eqNullGuard(name, mk(NodeKind::Array, nameLine, {Slot::null()}), nameLine));
        } else if (def.tag != Slot::Tag::Null) {
            if (firstDefault < 0) firstDefault = (int)out.size();
            const std::string hid = freshSynthetic("dflt");
            // 定义点求值一次：初值语句交给外层语句表（appendStmt 摊平）。
            paramInits_.push_back(mk(NodeKind::VarDeclaration, nameLine,
                                     {strSlot(hid), def}));
            paramPrologue_.push_back(
                eqNullGuard(name, identSlot(hid, nameLine), nameLine));
            out.push_back(strSlot(name));
        } else {
            if (seenRest) {
                bad("可变参数必须是最后一个形参（'" + name + "' 出现在它之后）", nameLine);
            }
            if (firstDefault >= 0) {
                bad("默认参数之后不能再出现必填参数：'" + name +
                        "' （缺省只在尾部生效，否则位置绑定有歧义）",
                    nameLine);
            }
            out.push_back(strSlot(name));
        }
        if (!isPunct(",")) break;
        advance();
    }

    const int nNamed = paramRestIdx_ >= 0 ? paramRestIdx_ : (int)out.size();
    paramRequired_ = firstDefault < 0 ? nNamed : firstDefault;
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
    // 【F-PARAMS】屏障：类体成员列表不摊平注入语句 —— 前一个方法留下的
    // 「默认值初值」属于**类声明外**的语句表，若被下一个方法的 parseMethodBody
    // 摊平进来，就变成方法内的局部初始化（默认值每次调用重算 + 作用域错位）。
    std::vector<Slot> outerPending = std::move(pendingStatements_);
    pendingStatements_.clear();
    struct Restore {
        Parser* p;
        std::vector<Slot>* outer;
        ~Restore() {
            if (!p->pendingStatements_.empty()) {
                std::vector<Slot> merged = std::move(*outer);
                for (const Slot& s : p->pendingStatements_) merged.push_back(s);
                p->pendingStatements_ = std::move(merged);
            } else if (!outer->empty()) {
                p->pendingStatements_ = std::move(*outer);
            }
        }
    } restore{this, &outerPending};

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
    std::vector<Slot> params = parseParams(kParamMethod);
    expectPunct(")");
    std::vector<Slot> body = parseMethodBody();
    if (!hasType) retType = "any_t";
    // 行号：有类型 → 0（p[1] 是非终结符 type_specifier）；
    //       省类型 → FUNC token 行号（p[1] 是终止符）。实测两态都如此。
    const uint32_t line = hasType ? 0 : funcTok.line;
    prependParamPrologue(&body);
    Slot node = mk(NodeKind::Method, line,
                   {strSlot(retType), strSlot(name), listSlot(params),
                    listSlot(std::move(body))});
    // 默认值初值落到外层语句表（= 类声明之前），方法间按声明序累积。
    finishParams(node.idx, params);
    return node;
}

Slot Parser::parseMacroDecl() {
    const Token kw = cur_;  // macro
    advance();
    const std::string name = expectIdent();
    expectPunct("(");
    std::vector<Slot> params = parseParams(kParamMacro);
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

// ---------------------------------------------------------------- 【F-SWITCH】
// switch 是**纯前端语法糖**：选择子求值一次存进合成全局临时量，各 case 标签
// 变成 if/eif 的相等比较链，default 变成 else。后端零改动（既有的 ==／分支
// 语义就是定价本身），因此不可能引入新的运行期行为面。
//
// 语义（写进用例，见 testing/cases/native/feat_switch*.qot）：
//   * 选择子只求值一次（副作用只发生一次）；
//   * **无贯穿**（QOT 没有 break，stop 是循环专用）：每个 case 独立成组；
//   * `case A, B:` 与「连写的空 case 组」等价于同一个体的多标签（C 系
//     stacked labels 的意图保留）；
//   * default 至多一个，位置任意（语义上等价于 else）；
//   * 重复标签：字面量可判 → 编译期致命（非字面量表达式无法静态判重）。
namespace {
// 标签 → 真实字面量槽：`case 1:` 的标签是 literal **节点**，判重要看它的值。
Slot labelLiteral(const Slot& s, Ast* ast) {
    if (s.tag != Slot::Tag::Node) return Slot::null();
    const Node& n = ast->nodeAt(s.idx);
    if (n.kind == NodeKind::Literal) return n.f[0];
    if (n.kind == NodeKind::Parenthesized) return labelLiteral(n.f[0], ast);
    if (n.kind == NodeKind::UnaryOp && n.f[0].tag == Slot::Tag::Str) {
        const std::string& op = ast->strAt(n.f[0].idx);
        if (op == "UMINUS") {
            Slot v = labelLiteral(n.f[1], ast);
            if (v.tag == Slot::Tag::Int) return Slot::ofInt(-v.ival);
            if (v.tag == Slot::Tag::Float) return Slot::ofFloat(-v.fval);
        }
    }
    return Slot::null();
}

// 字面量 case 标签的静态判重（数值按 double 口径，与 `==` 的 EQ 语义一致）。
bool sameLiteralLabel(const Slot& a, const Slot& b, Ast* ast) {
    if (a.tag != b.tag) {
        // int/float 在 EQ 口径下同属「数值」面：1 与 1.0 是重复标签。
        const bool an = a.tag == Slot::Tag::Int || a.tag == Slot::Tag::Float ||
                        a.tag == Slot::Tag::BigInt;
        const bool bn = b.tag == Slot::Tag::Int || b.tag == Slot::Tag::Float ||
                        b.tag == Slot::Tag::BigInt;
        if (!an || !bn) return false;
    }
    switch (a.tag) {
        case Slot::Tag::Int:
            if (b.tag == Slot::Tag::Int) return a.ival == b.ival;
            if (b.tag == Slot::Tag::Float) return (double)a.ival == b.fval;
            return false;
        case Slot::Tag::Float:
            if (b.tag == Slot::Tag::Float) return a.fval == b.fval;
            if (b.tag == Slot::Tag::Int) return a.fval == (double)b.ival;
            return false;
        case Slot::Tag::Str:
        case Slot::Tag::Bytes:
            return b.tag == a.tag && ast->strAt(a.idx) == ast->strAt(b.idx);
        case Slot::Tag::Bool:
            return b.tag == Slot::Tag::Bool && (a.ival != 0) == (b.ival != 0);
        case Slot::Tag::Null:
            return b.tag == Slot::Tag::Null;
        default:
            return false;  // BigInt/容器/表达式：不做静态判重
    }
}
}  // namespace

Slot Parser::parseSwitch() {
    const Token kw = cur_;  // switch
    advance();
    expectPunct("(");
    Slot selector = parseExpression();
    expectPunct(")");
    expectPunct("{");

    struct Group {
        std::vector<Slot> labels;
        std::vector<Slot> body;
        bool isDefault = false;
        uint32_t line = 0;
    };
    std::vector<Group> groups;
    bool sawDefault = false;

    while (!isPunct("}")) {
        if (isEof()) failEof();
        if (isKw("case")) {
            const Token ct = cur_;
            advance();
            Group g;
            g.line = ct.line;
            g.labels.push_back(parseExpression());
            while (isPunct(",")) {
                advance();
                g.labels.push_back(parseExpression());
            }
            if (!isColon()) fail(cur_);
            advance();
            groups.push_back(std::move(g));
            continue;
        }
        if (isKw("default")) {
            const Token dt = cur_;
            if (sawDefault) {
                Diag d;
                d.code = 1000;
                d.level = Level::Error;
                d.file = src_.path();
                d.line = dt.line;
                d.col = dt.col;
                d.message = "switch 只能有一个 default 子句";
                throw CompileError(std::move(d));
            }
            sawDefault = true;
            advance();
            if (!isColon()) fail(cur_);
            advance();
            Group g;
            g.line = dt.line;
            g.isDefault = true;
            groups.push_back(std::move(g));
            continue;
        }
        // 语句：必须已经出现过 case/default（否则 switch 体内不允许裸语句）。
        if (groups.empty()) {
            Diag d;
            d.code = 1000;
            d.level = Level::Error;
            d.file = src_.path();
            d.line = kw.line;
            d.col = kw.col;
            d.message = "switch 体内必须先写 case/default 标签，才能继续写语句";
            throw CompileError(std::move(d));
        }
        groups.back().body.push_back(parseStatement());
    }
    expectPunct("}");
    if (groups.empty()) {
        Diag d;
        d.code = 1000;
        d.level = Level::Error;
        d.file = src_.path();
        d.line = kw.line;
        d.col = kw.col;
        d.message = "switch 体内至少要有一个 case/default 子句";
        throw CompileError(std::move(d));
    }

    // C 系 stacked labels：空体、且不是 default 的组，把标签并入下一组。
    {
        std::vector<Group> merged;
        for (size_t i = 0; i < groups.size(); i++) {
            if (!groups[i].isDefault && groups[i].body.empty() && i + 1 < groups.size()) {
                for (const Slot& l : groups[i].labels)
                    groups[i + 1].labels.insert(groups[i + 1].labels.begin(), l);
                continue;
            }
            merged.push_back(std::move(groups[i]));
        }
        groups.swap(merged);
    }

    // 静态判重（只对可静态识别的字面量标签）。
    for (size_t i = 0; i < groups.size(); i++) {
        for (size_t k = i + 1; k < groups.size(); k++) {
            for (const Slot& rawA : groups[i].labels) {
                for (const Slot& rawB : groups[k].labels) {
                    const Slot a = labelLiteral(rawA, ast_);
                    const Slot b = labelLiteral(rawB, ast_);
                    if (a.tag == Slot::Tag::Null || b.tag == Slot::Tag::Null) continue;
                    if (sameLiteralLabel(a, b, ast_)) {
                        Diag d;
                        d.code = 1000;
                        d.level = Level::Error;
                        d.file = src_.path();
                        d.line = groups[k].line;
                        d.message = "switch 的 case 标签重复（同一字面量出现了两次）";
                        throw CompileError(std::move(d));
                    }
                }
            }
        }
    }

    const std::string tmp = freshSynthetic("sw");
    // 选择子只求值一次：合成临时量（加入注入队列，落在 if 之前）。
    pendingStatements_.push_back(
        mk(NodeKind::VarDeclaration, kw.line, {strSlot(tmp), selector}));

    Slot cond = Slot::null();
    Slot thenBlock = Slot::null();
    std::vector<Slot> eifs;
    Slot elseSlot = Slot::null();
    bool first = true;
    for (Group& g : groups) {
        Slot blockSlot = listSlot(std::move(g.body));
        if (g.isDefault) {
            elseSlot = mk(NodeKind::ElseClause, g.line, {blockSlot});
            continue;
        }
        // 多标签 → 相等比较的 OR 链。
        Slot c = Slot::null();
        for (const Slot& l : g.labels) {
            Slot eq = mk(NodeKind::BinaryOp, g.line,
                         {strSlot("=="),
                          mk(NodeKind::Identifier, g.line, {strSlot(tmp)}), l});
            c = (c.tag == Slot::Tag::Null)
                    ? eq
                    : mk(NodeKind::BinaryOp, g.line, {strSlot("||"), c, eq});
        }
        if (first) {
            cond = c;
            thenBlock = blockSlot;
            first = false;
        } else {
            eifs.push_back(mk(NodeKind::EifClause, g.line, {c, blockSlot}));
        }
    }
    if (first) {
        // 只有 default、没有任何 case：没有任何可分支的标签 —— 选择子仍要
        // 求值一次（副作用），随后无条件执行 default 体。**不能**用常量条件
        // 的 if 表达（`if (false) {}` 会被 astcomopt 折叠成语句位嵌套 list，
        // 见 bytecode.compileList 的既有「不可达 list 分支」口径 —— 那会把
        // default 体静默吞掉）。这里直接用「等于自身」的真条件：选择子已被
        // 存进临时量，等于自身恒真且**不是**常量折叠面。
        Slot selfEq = mk(NodeKind::BinaryOp, kw.line,
                         {strSlot("=="),
                          mk(NodeKind::Identifier, kw.line, {strSlot(tmp)}),
                          mk(NodeKind::Identifier, kw.line, {strSlot(tmp)})});
        cond = selfEq;
        thenBlock = listSlot({});
    }
    Slot eifSlot = eifs.empty() ? Slot::null()
                                : listSlot(std::move(eifs));
    return mk(NodeKind::IfStatement, kw.line, {cond, thenBlock, eifSlot, elseSlot});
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
    // 【F-FINALLY】`try { } [catch [(e)] { }] finally { }`
    //   * 只有 catch → 既有 TryStatement（3 字段，dump 口径不变）；
    //   * 含 finally → TryFinallyStatement（4 字段，独立 kind）。
    // 两者都没有 → 语法错误。
    const Token kw = cur_;  // try
    advance();
    std::vector<Slot> body = parseBlock();
    Slot catchVar = Slot::null();
    std::vector<Slot> cbody;
    bool hasCatch = false;
    if (isKw("catch")) {
        advance();
        hasCatch = true;
        if (isPunct("(")) {
            advance();
            const std::string name = expectIdent();
            expectPunct(")");
            catchVar = strSlot(name);
        }
        cbody = parseBlock();
    }
    if (isKw("finally")) {
        advance();
        std::vector<Slot> fbody = parseBlock();
        Slot catchBodySlot =
            hasCatch ? listSlot(std::move(cbody)) : Slot::null();
        return mk(NodeKind::TryFinallyStatement, kw.line,
                  {listSlot(std::move(body)), catchVar, catchBodySlot,
                   listSlot(std::move(fbody))});
    }
    if (!hasCatch) fail(cur_);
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

    // 【F-SUGAR】逻辑赋值 ??= / &&= / ||= 归入复合赋值族。
    const bool isCompound = isOp("+=") || isOp("-=") || isOp("*=") || isOp("/=") ||
                            isOp("%=") || isOp("??=") || isOp("&&=") || isOp("||=");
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
            // 【F-SUGAR】逻辑赋值脱糖：x ??= rhs → x = (x ?? rhs) 等。
            // ?? 在 bytecode 层短路且左侧只求值一次；&&/|| 沿用既有用法。
            Slot left = mk(NodeKind::Identifier, first.line, {strSlot(name)});
            std::string binOp = op.substr(0, op.size() - 1);  // 去尾部 '='
            if (op == "&&=" || op == "||=" || op == "??=") {
                Slot bin = mk(NodeKind::BinaryOp, first.line,
                              {strSlot(binOp), left, rhs});
                return mk(NodeKind::Assignment, first.line, {strSlot(name), bin});
            }
            char opBuf[2] = {op[0], '\0'};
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
            // 【F-SUGAR】字段逻辑赋值：obj->f ??= rhs → obj->f = (obj->f ?? rhs)。
            std::string binOp = (op == "??=" || op == "&&=" || op == "||=")
                                    ? op.substr(0, op.size() - 1)
                                    : std::string(1, op[0]);
            Slot bin = mk(NodeKind::BinaryOp, 0,
                          {strSlot(binOp), lhs, rhs});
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
    // 【F-SUGAR】空值合并 `??`（右结合，优先级低于 ||、高于三元）：
    // 保持为 BinaryOp("??")，由 bytecode 层特判生成短路代码（a 只求值一次）。
    // 右侧递归走完整优先级链，天然实现 a ?? b ?? c → a ?? (b ?? c)。
    if (isOp("??")) {
        advance();
        Slot rhs = parseExpression();
        base = mk(NodeKind::BinaryOp, 0, {strSlot("??"), base, rhs});
    }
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

// 【F-SUGAR】切片脱糖：slice(base, start, end) → str_slice(base, start, end)。
// 省略起点用 0；省略终点用 INT_MAX（runtime 的 str_slice 会把超长截到 len，
// 因此 base 只求值一次，无需 str_len(base)）。
Slot Parser::sliceCall(Slot base, Slot start, Slot end, uint32_t line) {
    std::vector<Slot> args{base, start, end};
    return mk(NodeKind::FunctionCall, line,
              {strSlot("str_slice"), listSlot(std::move(args))});
}

// 【F-SUGAR】下标/切片后缀统一解析。
//   base[idx]       → ArrayIndex（Ident 首次）/ ArrayIndexChain（其余）
//   base[a:b]       → str_slice(base, a, b)
//   base[:b]/[a:]/[:] → 省略边界的 str_slice
Slot Parser::parseBracketSuffix(Slot base, uint32_t line) {
    // 调用前 cur_ == '['
    advance();
    Slot start;
    bool startOmitted = isColon();
    if (!startOmitted) start = parseExpression();
    if (isColon()) {
        advance();
        // 省略边界必须是 Literal **节点**（不是裸 Slot::ofInt）——sema 的
        // visitFunctionCall 只统计 Node 参数，裸整数会被当成无形参跳过。
        Slot end = mk(NodeKind::Literal, line, {Slot::ofInt(2147483647)});
        if (!isPunct("]")) end = parseExpression();
        expectPunct("]");
        if (startOmitted) start = mk(NodeKind::Literal, line, {Slot::ofInt(0)});
        return sliceCall(base, start, end, line);
    }
    expectPunct("]");
    const Node& nb = ast_->nodeAt(base.idx);
    if (nb.kind == NodeKind::Identifier) {
        return mk(NodeKind::ArrayIndex, line, {nb.f[0], start});
    }
    return mk(NodeKind::ArrayIndexChain, line, {base, start});
}

Slot Parser::parsePostfix(Slot base) {
    for (;;) {
        if (isOp("->")) {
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
            continue;
        }
        // 【F-SUGAR】可选链 `?.`：`a?.b` → `a == null ? null : a->b`。
        // base 存入合成临时槽只求值一次；TernaryExpr 在 bytecode 层短路。
        if (isOp("?.")) {
            advance();
            const std::string member = expectIdent();
            const std::string tmp = freshSynthetic("oc");
            pendingStatements_.push_back(
                mk(NodeKind::VarDeclaration, 0, {strSlot(tmp), base}));
            Slot tmpId = mk(NodeKind::Identifier, 0, {strSlot(tmp)});
            Slot nil = mk(NodeKind::Literal, 0, {Slot::null()});
            Slot cond = mk(NodeKind::BinaryOp, 0, {strSlot("=="), tmpId, nil});
            Slot fa = mk(NodeKind::FieldAccess, 0, {tmpId, strSlot(member)});
            Slot nil2 = mk(NodeKind::Literal, 0, {Slot::null()});
            base = mk(NodeKind::TernaryExpr, 0, {cond, nil2, fa});
            continue;
        }
        // 注意：通用 `expr[..]` 后缀刻意不在这里支持——`g()[0]`（函数调用
        // 结果直接下标）是既有负例契约（err_call_result_index.qot）。切片
        // 只在 Ident/FieldAccess 等可寻址位置由 parsePrimaryBase 分支处理。
        break;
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
            // 歧义类型关键字在表达式位按标识符解析（`str(x)` / `arr[0]`）。
            if (isAmbiguousNativeKw(t.text)) {
                advance();
                const std::string name = t.text;
                if (isPunct("(")) {
                    advance();
                    std::vector<Slot> args;
                    const bool nonEmpty = parseExprListOpt(&args);
                    expectPunct(")");
                    return mk(NodeKind::FunctionCall, t.line,
                              {strSlot(name), nonEmpty ? listSlot(std::move(args))
                                                       : Slot::null()});
                }
                if (isPunct("[")) {
                    Slot base = mk(NodeKind::Identifier, t.line, {strSlot(name)});
                    base = parseBracketSuffix(base, t.line);
                    while (isPunct("[")) base = parseBracketSuffix(base, 0);
                    return base;
                }
                return mk(NodeKind::Identifier, t.line, {strSlot(name)});
            }
            // lambda：FUNC LPAREN parameter_list_opt RPAREN ARROW expression
            if (t.text == "func") {
                advance();
                expectPunct("(");
                std::vector<Slot> params = parseParams(kParamLambda);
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
                // 【F-SUGAR】统一走后缀解析：普通索引保持 ArrayIndex/Chain
                // 原形状（对拍不变），含 `:` 时脱糖为 str_slice。
                Slot base = mk(NodeKind::Identifier, t.line, {strSlot(name)});
                base = parseBracketSuffix(base, t.line);
                while (isPunct("[")) {
                    base = parseBracketSuffix(base, 0);
                }
                return base;
            }
            if (cur_.type == Tok::DColon) {
                advance();
                const std::string mname = expectIdent();
                if (!isPunct("(")) {
                    // `mod##member` 值引用（模块常量/变量/函数值）：编码为可被
                    // qmod 字符串重映射为 mangle 名的标识符。
                    return mk(NodeKind::Identifier, t.line, {strSlot(name + "##" + mname)});
                }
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
