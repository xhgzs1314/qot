#include "qotc/common.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstring>

namespace qotc {

// ---------------------------------------------------------------- 诊断格式
// 逐字符复刻 error_system.QOTError.format(color)：
//   \033[31m[错误] [1000]\033[0m
//   \033[1m<message>\033[0m
//     --> file:line(N)
//     |
//     | <source>
//     |   ^
// 注意返回串不带尾换行（Python 侧由 print 补）。
std::string Diag::format(bool color) const {
    const char* levelStr = "错误";
    switch (level) {
        case Level::Fatal: levelStr = "致命错误"; break;
        case Level::Warning: levelStr = "警告"; break;
        case Level::Info: levelStr = "信息"; break;
        case Level::Debug: levelStr = "调试"; break;
        default: levelStr = "错误"; break;
    }
    std::string out;
    std::string codeStr = std::string("[") + levelStr + "] [" + std::to_string(code) + "]";
    if (color) {
        out += "\033[31m";
        out += codeStr;
        out += "\033[0m\n";
        out += "\033[1m";
        out += message;
        out += "\033[0m";
    } else {
        out += codeStr;
        out += "\n";
        out += message;
    }
    if (!file.empty()) {
        out += "\n  --> " + file + ":line(" + std::to_string(line) + ")";
    }
    if (!sourceLine.empty()) {
        out += "\n  |";
        out += "\n  | " + sourceLine;
        if (col > 0) {
            out += "\n  | ";
            out.append((size_t)(col - 1), ' ');
            out += "^";
        }
    }
    return out;
}

// ---------------------------------------------------------------- UTF-8
void appendUtf8(std::string* out, char32_t cp) {
    if (cp < 0x80) {
        out->push_back((char)cp);
    } else if (cp < 0x800) {
        out->push_back((char)(0xC0 | (cp >> 6)));
        out->push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out->push_back((char)(0xE0 | (cp >> 12)));
        out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out->push_back((char)(0xF0 | (cp >> 18)));
        out->push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back((char)(0x80 | (cp & 0x3F)));
    }
}

namespace {

// 严格 UTF-8 解码（拒绝过长编码 / 代理区 / >U+10FFFF），与 Python 的
// UnicodeDecodeError 判定一致。
bool decodeUtf8(const std::string& raw, std::vector<char32_t>* out) {
    out->clear();
    out->reserve(raw.size());
    size_t i = 0;
    const size_t n = raw.size();
    while (i < n) {
        const unsigned char c = (unsigned char)raw[i];
        if (c < 0x80) {
            out->push_back((char32_t)c);
            i++;
            continue;
        }
        if (c >= 0xC2 && c <= 0xDF) {
            if (i + 1 >= n || ((unsigned char)raw[i + 1] & 0xC0) != 0x80) return false;
            out->push_back((char32_t)(((c & 0x1F) << 6) | ((unsigned char)raw[i + 1] & 0x3F)));
            i += 2;
            continue;
        }
        if (c >= 0xE0 && c <= 0xEF) {
            if (i + 2 >= n) return false;
            const unsigned char c1 = (unsigned char)raw[i + 1];
            const unsigned char c2 = (unsigned char)raw[i + 2];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
            if (c == 0xE0 && c1 < 0xA0) return false;
            if (c == 0xED && c1 >= 0xA0) return false;
            out->push_back((char32_t)(((c & 0x0F) << 12) | ((c1 & 0x3F) << 6) |
                                      (c2 & 0x3F)));
            i += 3;
            continue;
        }
        if (c >= 0xF0 && c <= 0xF4) {
            if (i + 3 >= n) return false;
            const unsigned char c1 = (unsigned char)raw[i + 1];
            const unsigned char c2 = (unsigned char)raw[i + 2];
            const unsigned char c3 = (unsigned char)raw[i + 3];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80)
                return false;
            if (c == 0xF0 && c1 < 0x90) return false;
            if (c == 0xF4 && c1 >= 0x90) return false;
            out->push_back((char32_t)(((c & 0x07) << 18) | ((c1 & 0x3F) << 12) |
                                      ((c2 & 0x3F) << 6) | (c3 & 0x3F)));
            i += 4;
            continue;
        }
        return false;
    }
    return true;
}

}  // namespace

bool SourceFile::load(const std::string& path, Diag* err) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        err->file = path;
        err->line = 0;
        if (errno == ENOENT) {
            err->code = 3001;
            err->message = "文件不存在: " + path;
        } else if (errno == EACCES) {
            err->code = 3005;
            err->message = "没有权限读取文件: " + path;
        } else {
            err->code = 3000;
            err->message = "无法读取文件: " + path;
        }
        return false;
    }
    std::string raw;
    char buf[65536];
    size_t got = 0;
    while ((got = std::fread(buf, 1, sizeof(buf), f)) > 0) raw.append(buf, got);
    const bool readBad = std::ferror(f) != 0;
    std::fclose(f);
    if (readBad) {
        err->code = 3000;
        err->message = "无法读取文件: " + path;
        err->file = path;
        return false;
    }
    return fromText(raw, path, this, err);
}

bool SourceFile::fromText(const std::string& rawUtf8, const std::string& path,
                          SourceFile* out, Diag* err) {
    std::vector<char32_t> decoded;
    if (!decodeUtf8(rawUtf8, &decoded)) {
        err->code = 3000;  // ERR_IO_GENERAL
        err->message = "文件编码错误，无法以UTF-8编码读取: " + path;
        err->file = path;
        return false;
    }

    // 换行归一化：Python 文本模式把 \r\n 与孤立 \r 都变成 \n。
    std::vector<char32_t> norm;
    norm.reserve(decoded.size());
    for (size_t i = 0; i < decoded.size(); i++) {
        if (decoded[i] == U'\r') {
            norm.push_back(U'\n');
            if (i + 1 < decoded.size() && decoded[i + 1] == U'\n') i++;
        } else {
            norm.push_back(decoded[i]);
        }
    }

    out->path_ = path;
    out->text_.clear();
    out->cpByte_.clear();
    out->cpByte_.reserve(norm.size());
    out->text_.reserve(rawUtf8.size());
    for (char32_t cp : norm) {
        out->cpByte_.push_back((uint32_t)out->text_.size());
        appendUtf8(&out->text_, cp);
    }
    out->cps_ = std::move(norm);

    out->lineStart_.clear();
    out->lineStart_.push_back(0);
    for (size_t i = 0; i < out->text_.size(); i++) {
        if (out->text_[i] == '\n') out->lineStart_.push_back((uint32_t)(i + 1));
    }
    return true;
}

std::string SourceFile::lineText(int line1) const {
    if (line1 < 1 || (size_t)line1 > lineStart_.size()) return std::string();
    const size_t b = lineStart_[(size_t)line1 - 1];
    size_t e = ((size_t)line1 < lineStart_.size()) ? lineStart_[(size_t)line1]
                                                   : text_.size();
    while (e > b && text_[e - 1] == '\n') e--;
    return text_.substr(b, e - b);
}

int SourceFile::lineOfCp(size_t cpIndex) const {
    if (cpIndex >= cpByte_.size()) cpIndex = cpByte_.empty() ? 0 : cpByte_.size() - 1;
    const uint32_t byteOff = cpByte_.empty() ? 0 : cpByte_[cpIndex];
    // lineStart_ 升序，找最后一个 <= byteOff 的位置。
    auto it = std::upper_bound(lineStart_.begin(), lineStart_.end(), byteOff);
    if (it == lineStart_.begin()) return 1;
    return (int)(it - lineStart_.begin());
}

// ---------------------------------------------------------------- 格式化
std::string pyReprInt(int64_t v) { return std::to_string(v); }

std::string pyReprDouble(double v) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v < 0 ? "-inf" : "inf";
    const bool neg = std::signbit(v);
    const double a = neg ? -v : v;

    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf) - 1, a,
                                   std::chars_format::scientific);
    if (res.ec != std::errc()) return neg ? "-0.0" : "0.0";
    *res.ptr = '\0';

    // 解析 "d[.ddd]e±XX" -> digits + decpt（小数点位置）。
    const char* p = buf;
    std::string digits;
    digits.push_back(*p++);
    while (*p && *p != 'e' && *p != 'E') {
        if (*p != '.') digits.push_back(*p);
        p++;
    }
    int exp10 = 0;
    if (*p == 'e' || *p == 'E') {
        p++;
        int sign = 1;
        if (*p == '+') {
            p++;
        } else if (*p == '-') {
            sign = -1;
            p++;
        }
        while (*p >= '0' && *p <= '9') {
            exp10 = exp10 * 10 + (*p - '0');
            p++;
        }
        exp10 *= sign;
    }
    int decpt = exp10 + 1;

    // to_chars 已给 shortest，但保险起见去掉尾随零（保留至少 1 位）。
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();

    std::string out;
    if (neg) out.push_back('-');
    if (decpt <= -4 || decpt > 16) {
        out.push_back(digits[0]);
        if (digits.size() > 1) {
            out.push_back('.');
            out.append(digits, 1, digits.size() - 1);
        }
        const int e = decpt - 1;
        out.push_back('e');
        out.push_back(e < 0 ? '-' : '+');
        const int ae = e < 0 ? -e : e;
        char eb[16];
        std::snprintf(eb, sizeof(eb), "%02d", ae);
        out += eb;
    } else if (decpt <= 0) {
        out += "0.";
        out.append((size_t)(-decpt), '0');
        out += digits;
    } else if ((size_t)decpt >= digits.size()) {
        out += digits;
        out.append((size_t)decpt - digits.size(), '0');
        out += ".0";
    } else {
        out.append(digits, 0, (size_t)decpt);
        out.push_back('.');
        out.append(digits, (size_t)decpt, digits.size() - (size_t)decpt);
    }
    return out;
}

std::string escapeForDump(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\t': out += "\\t"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            default:
                if (c < 0x20 || c == 0x7F) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\x%02x", c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
                break;
        }
    }
    return out;
}

}  // namespace qotc
