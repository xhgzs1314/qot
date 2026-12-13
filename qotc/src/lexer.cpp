#include "qotc/lexer.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace qotc {

const char* tokName(Tok t) {
    switch (t) {
        case Tok::Eof: return "EOF_TOKEN";
        case Tok::Annotation: return "ANNOTATION";
        case Tok::Number: return "NUMBER";
        case Tok::String: return "STRING";
        case Tok::Bytes: return "STRING";  // Python 侧类型仍是 STRING（值为 bytes）
        case Tok::Bool: return "BOOLEAN";
        case Tok::Null: return "NULL";
        case Tok::Ident: return "IDENTIFIER";
        case Tok::Keyword: return "KEYWORD";
        case Tok::Oper: return "OPERATOR";
        case Tok::Punct: return "PUNCTUATOR";
        case Tok::DictStart: return "DICT_START";
        case Tok::DictEnd: return "DICT_END";
        case Tok::Colon: return "COLON";
        case Tok::FuncRef: return "FUNCTION_REF";
        case Tok::DColon: return "DCOLON";
    }
    return "UNKNOWN";
}

namespace {

inline bool isDigit(char32_t c) { return c >= U'0' && c <= U'9'; }

inline bool isIdentStart(char32_t c) {
    return c == U'_' || (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z') ||
           (c >= 0x4E00 && c <= 0x9FA5);  // 与 Python 的 \u4e00-\u9fa5 一致
}

inline bool isIdentCont(char32_t c) { return isIdentStart(c) || isDigit(c); }

inline bool isSpaceForStrip(char32_t c) {
    return c == U' ' || c == U'\t' || c == U'\n' || c == U'\r' || c == U'\v' ||
           c == U'\f';
}

std::string replaceAll(const std::string& s, const char* from, const char* to) {
    const size_t flen = std::strlen(from);
    const size_t tlen = std::strlen(to);
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        if (i + flen <= s.size() && std::memcmp(s.data() + i, from, flen) == 0) {
            out.append(to, tlen);
            i += flen;
        } else {
            out.push_back(s[i]);
            i++;
        }
    }
    return out;
}

bool isKeyword(const std::string& s) {
    static const char* kKeywords[] = {
        "if",     "else",   "eif",    "loop",   "for",    "in",     "func",
        "return", "var",    "const",  "stop",   "number_t", "string_t",
        "boolean_t", "array_t", "any_t", "require", "try", "catch", "throw",
        "continue", "by",   "class",  "macro",
        // 【F-SWITCH】switch/case/default：纯前端语法糖（降糖到 if/eif/else）。
        // case/default 只在 switch 体内是关键字位置（解析器按上下文消费），
        // 词法层登记为关键字即可 —— 无既有语料把这三个词当标识符用（对拍
        // 语料 218 例实测无冲突）。
        "switch", "case", "default",
        // 【F-FINALLY】finally 子句关键字。
        "finally",
        // 【可鉴符】静态原生域类型关键字（opt-in；旧代码零改动）。
        "i32", "u32", "i64", "u64", "f32", "f64", "bool", "ptr", "str", "arr",
        "dict", "any"};
    for (const char* k : kKeywords) {
        if (s == k) return true;
    }
    return false;
}

// 与 token_char.py 的 t_OPERATOR 正则交替顺序等价（同长度互斥，长优先）。
const char* const kOperators[] = {
    // 【F-SUGAR】表达式便利：长运算符必须排在短运算符之前。
    // `??=` / `?.` / `??` 先于 `?`；`&&=` 先于 `&&`；`||=` 先于 `||`。
    "??=", "&&=", "||=", "?.", "??",
    // 【S1-BITOPS】`^^` 必须在 `^` 之前（长优先；与 token_char.py 正则同序）。
    "..", "^^", "+=", "-=", "*=", "/=", "%=", "==", "!=", "<=", ">=", "<<", ">>",
    "++", "--", "->", "&&", "||", "::", "=",  "<",  ">",  "+",  "-",  "*",
    "/",  "%",  "!",  "&",  "|",  "^",  "~",  "?",  "@",  ":"};

const char* const kPunctuators[] = {"(", ")", "{", "}", "[", "]", ";", ",", "."};

}  // namespace

bool Lexer::matchAscii(const char* s) const {
    size_t p = pos_;
    for (const char* q = s; *q; ++q, ++p) {
        if (p >= src_.size() || src_.cps()[p] != (char32_t)(unsigned char)*q) return false;
    }
    return true;
}

std::string Lexer::sliceBytes(size_t beginCp, size_t endCp) const {
    const std::vector<uint32_t>& cb = src_.cpByte();
    const size_t textSize = src_.text().size();
    const size_t b = beginCp < cb.size() ? cb[beginCp] : textSize;
    const size_t e = endCp < cb.size() ? cb[endCp] : textSize;
    if (e <= b) return std::string();
    return src_.text().substr(b, e - b);
}

Token Lexer::make(Tok type, size_t startCp, size_t endCp) const {
    Token t;
    t.type = type;
    t.line = line_;
    t.col = (int)startCp;
    const std::vector<uint32_t>& cb = src_.cpByte();
    const size_t textSize = src_.text().size();
    t.byteOff = startCp < cb.size() ? cb[startCp] : (uint32_t)textSize;
    const uint32_t endOff = endCp < cb.size() ? cb[endCp] : (uint32_t)textSize;
    t.byteLen = endOff > t.byteOff ? endOff - t.byteOff : 0;
    return t;
}

Token Lexer::numberToken(size_t startCp, size_t endCp, int64_t iv,
                         const std::string& decText, bool big) {
    Token t = make(Tok::Number, startCp, endCp);
    t.ival = iv;
    t.intText = decText;
    t.intBig = big;
    t.text = sliceBytes(startCp, endCp);
    return t;
}

Token Lexer::floatToken(size_t startCp, size_t endCp, double fv) {
    Token t = make(Tok::Number, startCp, endCp);
    t.fval = fv;
    t.isFloat = true;
    t.text = sliceBytes(startCp, endCp);
    return t;
}

bool Lexer::scanRadix(int radix, int64_t* out, size_t* endCp, std::string* decText,
                      bool* big) {
    // pos_ 指向 '0'，pos_+1 是 x/b/o 前缀。用十进制字符串做进位运算，
    // 覆盖 Python int 的任意精度（语料里有 2^63 这类字面量）。
    size_t p = pos_ + 2;
    const size_t start = p;
    std::string dec = "0";
    while (p < src_.size()) {
        const char32_t ch = src_.cps()[p];
        int d = -1;
        if (ch >= U'0' && ch <= U'9')
            d = (int)(ch - U'0');
        else if (ch >= U'a' && ch <= U'f')
            d = (int)(ch - U'a') + 10;
        else if (ch >= U'A' && ch <= U'F')
            d = (int)(ch - U'A') + 10;
        else
            break;
        if (d >= radix) break;
        int carry = d;
        for (int i = (int)dec.size() - 1; i >= 0; i--) {
            const int v = (dec[(size_t)i] - '0') * radix + carry;
            dec[(size_t)i] = (char)('0' + (v % 10));
            carry = v / 10;
        }
        while (carry > 0) {
            dec.insert(dec.begin(), (char)('0' + (carry % 10)));
            carry /= 10;
        }
        p++;
    }
    if (p == start) return false;
    const bool isBig = dec.size() > 19 ||
                       (dec.size() == 19 && dec > "9223372036854775807");
    *out = isBig ? 0 : (int64_t)std::strtoll(dec.c_str(), nullptr, 10);
    *big = isBig;
    *decText = dec;
    *endCp = p;
    return true;
}

void Lexer::unknownChar() {
    if (unknownWarnings_ < kMaxWarnings) {
        std::fprintf(stderr, "警告: 未知字符 (ASCII: %u) (行 %d, 列 %zu)\n",
                     (unsigned)at(pos_), line_, pos_);
        unknownWarnings_++;
    } else if (unknownWarnings_ == kMaxWarnings) {
        std::fprintf(stderr, "警告: 未知字符警告已达上限，不再显示警告\n");
        unknownWarnings_++;
    }
    pos_++;
}

Token Lexer::lexQuoted(size_t startCp, size_t quoteCp, char32_t quote, bool asBytes) {
    size_t p = quoteCp + 1;
    std::string raw;
    bool closed = false;
    while (p < src_.size()) {
        const char32_t ch = src_.cps()[p];
        if (ch == U'\\') {
            if (p + 1 < src_.size()) {
                appendUtf8(&raw, ch);
                appendUtf8(&raw, src_.cps()[p + 1]);
                p += 2;
                continue;
            }
            break;  // 反斜杠挂在文件末尾：按未闭合处理
        }
        if (ch == quote) {
            closed = true;
            p++;
            break;
        }
        appendUtf8(&raw, ch);
        p++;
    }
    if (!closed) {
        Diag d;
        d.code = 1008;  // ERR_SYNTAX_UNTERMINATED_STRING
        d.level = Level::Error;
        d.message = "字符串未正确闭合（行 " + std::to_string(line_) + "）";
        d.file = src_.path();
        d.line = line_;
        throw LexError(std::move(d));
    }
    pos_ = p;

    // Python 的「顺序 replace」解转义（不是标准转义解析）。
    // STRING 依次替换：反斜杠n / 反斜杠t / 反斜杠r / 反斜杠双引号 / 反斜杠单引号 / 双反斜杠；
    // L"" 与 U"" 不做「反斜杠单引号」这一步（U"" 最后再 encode('utf-8')）。
    std::string val = raw;
    val = replaceAll(val, "\\n", "\n");
    val = replaceAll(val, "\\t", "\t");
    val = replaceAll(val, "\\r", "\r");
    val = replaceAll(val, "\\\"", "\"");
    // 只有无前缀的 t_STRING 替换 \'（U""/L"" 形态不替换，与 Python 一致）。
    if (quoteCp == startCp) val = replaceAll(val, "\\'", "'");
    val = replaceAll(val, "\\\\", "\\");

    Token t = make(asBytes ? Tok::Bytes : Tok::String, startCp, pos_);
    t.text = std::move(val);
    return t;
}

Token Lexer::next() {
    for (;;) {
        if (pos_ >= src_.size()) {
            // ply 的 EOF 契约：lex.py:409 `self.lexpos = lexpos + 1` ——
            // EOF token 的 lexpos 比文本长度大 1（既有行为，照抄）。
            Token t;
            t.type = Tok::Eof;
            t.line = line_;
            t.col = (int)pos_ + 1;
            t.byteOff = (uint32_t)src_.text().size();
            t.byteLen = 0;
            return t;
        }
        const char32_t c = src_.cps()[pos_];

        // t_ignore = ' \t\r'
        if (c == U' ' || c == U'\t' || c == U'\r') {
            pos_++;
            continue;
        }
        // t_newline
        if (c == U'\n') {
            line_++;
            pos_++;
            continue;
        }
        // t_COMMENT = '//.*'（不产生 token）
        if (c == U'/' && at(pos_ + 1) == U'/') {
            while (pos_ < src_.size() && src_.cps()[pos_] != U'\n') pos_++;
            continue;
        }

        // t_ANNOTATION = '@-@-@.*'（必须独占一行；[5:].strip()）
        if (c == U'@' && matchAscii("@-@-@")) {
            if (pos_ > 0 && src_.cps()[pos_ - 1] != U'\n') {
                Diag d;
                d.code = 1000;
                d.level = Level::Error;
                d.message = "注解必须独占一行（行 " + std::to_string(line_) + "）";
                d.file = src_.path();
                d.line = line_;
                throw LexError(std::move(d));
            }
            const size_t start = pos_;
            pos_ += 5;
            const size_t textStart = pos_;
            while (pos_ < src_.size() && src_.cps()[pos_] != U'\n') pos_++;
            std::string raw = sliceBytes(textStart, pos_);
            size_t b = 0, e = raw.size();
            while (b < e) {
                // 按码点 trim 前导空白；ASCII 空白是单字节，直接按字节判断安全
                const unsigned char ch = (unsigned char)raw[b];
                if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' ||
                    ch == '\f')
                    b++;
                else
                    break;
            }
            while (e > b) {
                const unsigned char ch = (unsigned char)raw[e - 1];
                if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' ||
                    ch == '\f')
                    e--;
                else
                    break;
            }
            Token t = make(Tok::Annotation, start, pos_);
            t.text = raw.substr(b, e - b);
            return t;
        }

        // t_USTRING
        if (c == U'U' && at(pos_ + 1) == U'\"') {
            return lexQuoted(pos_, pos_ + 1, U'\"', /*asBytes=*/true);
        }
        // t_WSTRING
        if (c == U'L' && at(pos_ + 1) == U'\"') {
            return lexQuoted(pos_, pos_ + 1, U'\"', /*asBytes=*/false);
        }
        // t_STRING（带 (?<!L)(?<!U) 前视：紧邻的 L/U 前缀已被上面两条吃掉，
        // 这里只剩「前一个字符是 L/U 但当前是引号」的畸形形态 —— 交 t_error）
        if (c == U'\"' || c == U'\'') {
            const bool lookbehindLU =
                pos_ > 0 && (src_.cps()[pos_ - 1] == U'L' || src_.cps()[pos_ - 1] == U'U');
            if (!lookbehindLU) return lexQuoted(pos_, pos_, c, /*asBytes=*/false);
            unknownChar();
            continue;
        }

        // t_HEX_NUMBER / t_BIN_NUMBER / t_OCT_NUMBER
        if (c == U'0') {
            const char32_t n1 = at(pos_ + 1);
            int64_t iv = 0;
            size_t end = 0;
            std::string dec;
            bool big = false;
            if ((n1 == U'x' || n1 == U'X') && scanRadix(16, &iv, &end, &dec, &big)) {
                const size_t start = pos_;
                pos_ = end;
                return numberToken(start, end, iv, dec, big);
            }
            if ((n1 == U'b' || n1 == U'B') && scanRadix(2, &iv, &end, &dec, &big)) {
                const size_t start = pos_;
                pos_ = end;
                return numberToken(start, end, iv, dec, big);
            }
            if ((n1 == U'o' || n1 == U'O') && scanRadix(8, &iv, &end, &dec, &big)) {
                const size_t start = pos_;
                pos_ = end;
                return numberToken(start, end, iv, dec, big);
            }
        }

        // t_NUMBER = '\d+\.\d+|\d+'
        if (isDigit(c)) {
            const size_t start = pos_;
            size_t p = pos_;
            while (p < src_.size() && isDigit(src_.cps()[p])) p++;
            bool isFloat = false;
            if (p + 1 < src_.size() && src_.cps()[p] == U'.' &&
                isDigit(src_.cps()[p + 1])) {
                isFloat = true;
                p++;
                while (p < src_.size() && isDigit(src_.cps()[p])) p++;
            }
            const std::string s = sliceBytes(start, p);
            pos_ = p;
            if (isFloat) {
                return floatToken(start, p, std::strtod(s.c_str(), nullptr));
            }
            // 去前导零（Python 的 int('000123') == 123），保留至少 1 位。
            size_t nz = 0;
            while (nz + 1 < s.size() && s[nz] == '0') nz++;
            const std::string dec = s.substr(nz);
            const bool big = dec.size() > 19 ||
                             (dec.size() == 19 && dec > "9223372036854775807");
            const int64_t iv =
                big ? 0 : (int64_t)std::strtoll(dec.c_str(), nullptr, 10);
            return numberToken(start, p, iv, dec, big);
        }

        // t_DICT_START = '&<'
        if (c == U'&' && at(pos_ + 1) == U'<') {
            const size_t start = pos_;
            pos_ += 2;
            Token t = make(Tok::DictStart, start, pos_);
            t.text = "&<";
            return t;
        }
        // t_DICT_END = '>&'
        if (c == U'>' && at(pos_ + 1) == U'&') {
            const size_t start = pos_;
            pos_ += 2;
            Token t = make(Tok::DictEnd, start, pos_);
            t.text = ">&";
            return t;
        }
        // t_FUNCTION_REF = '&(?)'
        if (c == U'&' && at(pos_ + 1) == U'(' && at(pos_ + 2) == U'?' &&
            at(pos_ + 3) == U')') {
            const size_t start = pos_;
            pos_ += 4;
            Token t = make(Tok::FuncRef, start, pos_);
            t.text = "&(?)";
            return t;
        }
        // t_COLON = ':'
        if (c == U':') {
            const size_t start = pos_;
            pos_ += 1;
            Token t = make(Tok::Colon, start, pos_);
            t.text = ":";
            return t;
        }
        // t_DCOLON = '##'
        if (c == U'#' && at(pos_ + 1) == U'#') {
            const size_t start = pos_;
            pos_ += 2;
            Token t = make(Tok::DColon, start, pos_);
            t.text = "##";
            return t;
        }

        // t_OPERATOR（长优先）
        {
            bool hit = false;
            for (const char* op : kOperators) {
                if (matchAscii(op)) {
                    const size_t start = pos_;
                    const size_t len = std::strlen(op);
                    pos_ += len;
                    Token t = make(Tok::Oper, start, pos_);
                    t.text = op;
                    hit = true;
                    return t;
                }
            }
            if (hit) continue;
        }

        // t_PUNCTUATOR
        {
            bool hit = false;
            for (const char* pu : kPunctuators) {
                if (matchAscii(pu)) {
                    const size_t start = pos_;
                    pos_ += std::strlen(pu);
                    Token t = make(Tok::Punct, start, pos_);
                    t.text = pu;
                    hit = true;
                    return t;
                }
            }
            if (hit) continue;
        }

        // t_IDENTIFIER
        if (isIdentStart(c)) {
            const size_t start = pos_;
            size_t p = pos_ + 1;
            while (p < src_.size() && isIdentCont(src_.cps()[p])) p++;
            const std::string name = sliceBytes(start, p);
            pos_ = p;
            if (name == "true" || name == "false") {
                Token t = make(Tok::Bool, start, p);
                t.text = name;
                return t;
            }
            if (name == "null") {
                return make(Tok::Null, start, p);
            }
            if (isKeyword(name)) {
                Token t = make(Tok::Keyword, start, p);
                t.text = name;
                return t;
            }
            Token t = make(Tok::Ident, start, p);
            t.text = name;
            return t;
        }

        // t_error
        unknownChar();
    }
}

}  // namespace qotc
