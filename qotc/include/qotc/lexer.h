// QOT 词法器（qotc）—— 逐条复刻 token_char.py 的 ply.lex 规则。
//
// 复刻要点（对拍基线见 qotc/tools/tokens_py.py）：
//   * 规则优先级 = ply 按「函数定义行号」排序后的顺序（见 impl 里的注释）；
//   * Token.column 是「码点偏移」(lexpos)，不是列号、不是字节偏移；
//   * 字符串解转义是「顺序 replace」而非标准转义解析（Python 的既有行为）；
//   * 跨行字符串不增加行号（ply 只有 t_newline 会改 lineno）；
//   * 未知字符打印 stderr 警告（最多 5 条）后跳过，不中断。
#pragma once

#include "qotc/common.h"

namespace qotc {

enum class Tok : uint8_t {
    Eof = 0,
    Annotation,  // ANNOTATION
    Number,      // NUMBER
    String,      // STRING（str）
    Bytes,       // U"..."（Python 侧 type 仍为 STRING，但值是 bytes）
    Bool,        // BOOLEAN
    Null,        // 'NULL'
    Ident,       // IDENTIFIER
    Keyword,     // KEYWORD
    Oper,        // OPERATOR
    Punct,       // PUNCTUATOR
    DictStart,   // DICT_START
    DictEnd,     // DICT_END
    Colon,       // COLON
    FuncRef,     // FUNCTION_REF
    DColon,      // DCOLON
};

const char* tokName(Tok t);

// 词法硬错误（未闭合字符串 / 行内注解）。Parser 会把它包装成
// [2000] 词法分析错误（与 grammar.QotPlyParser.get_next_token 一致）。
struct LexError : CompileError {
    explicit LexError(Diag d) : CompileError(std::move(d)) {}
};

struct Token {
    Tok type = Tok::Eof;
    int line = 1;              // 1-based
    int col = 0;               // 0-based 码点偏移（= Python lexpos）
    uint32_t byteOff = 0;      // 源文本字节区间（诊断/切片用）
    uint32_t byteLen = 0;
    std::string text;          // 标识符/关键字/运算符/标点/注解/字符串值
    int64_t ival = 0;          // Number(int)，仅在 !intBig 时有效
    std::string intText;       // 整数的规范十进制文本（intBig 时唯一真相源）
    bool intBig = false;       // 超出 int64（Python int 任意精度；QOT 语料可出现 2^63）
    double fval = 0.0;         // Number(float)
    bool isFloat = false;
};

class Lexer {
  public:
    explicit Lexer(const SourceFile& src) : src_(src) {}

    // 返回下一个 token；到达末尾后持续返回 Eof（与 ply 的 token() 一致）。
    // 词法硬错误（未闭合字符串/行内注解）抛 CompileError。
    Token next();

    int unknownWarnings() const { return unknownWarnings_; }

  private:
    char32_t at(size_t i) const {
        return i < src_.size() ? src_.cps()[i] : (char32_t)0;
    }
    bool matchAscii(const char* s) const;
    std::string sliceBytes(size_t beginCp, size_t endCp) const;
    Token make(Tok type, size_t startCp, size_t endCp) const;
    Token numberToken(size_t startCp, size_t endCp, int64_t iv,
                      const std::string& decText, bool big);
    Token floatToken(size_t startCp, size_t endCp, double fv);

    Token lexQuoted(size_t startCp, size_t quoteCp, char32_t quote, bool asBytes);
    bool scanRadix(int radix, int64_t* out, size_t* endCp, std::string* decText,
                   bool* big);
    void unknownChar();

    const SourceFile& src_;
    size_t pos_ = 0;     // 码点索引
    int line_ = 1;       // 1-based
    int unknownWarnings_ = 0;
    static const int kMaxWarnings = 5;
};

}  // namespace qotc
