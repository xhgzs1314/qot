#include "qotc/inliner.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#ifdef _WIN32
#include <direct.h>
#define qot_getcwd _getcwd
#else
#include <unistd.h>
#define qot_getcwd getcwd
#endif

namespace qotc {

namespace {

bool isWordChar(unsigned char c) {
    return std::isalnum(c) != 0 || c == '_' || c >= 0x80;
}

bool isSpaceChar(char c) {
    return std::isspace((unsigned char)c) != 0;
}

bool startsWith(const std::string& s, const char* p) {
    const size_t n = std::strlen(p);
    return s.size() >= n && s.compare(0, n, p) == 0;
}

bool endsWithNoCase(const std::string& s, const char* p) {
    const size_t n = std::strlen(p);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++) {
        if (std::tolower((unsigned char)s[s.size() - n + i]) !=
            std::tolower((unsigned char)p[i]))
            return false;
    }
    return true;
}

std::string pyStrip(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && isSpaceChar(s[b])) b++;
    while (e > b && isSpaceChar(s[e - 1])) e--;
    return s.substr(b, e - b);
}

bool isAbsPath(const std::string& p) {
    if (p.size() >= 2 && std::isalpha((unsigned char)p[0]) && p[1] == ':') return true;
    return !p.empty() && (p[0] == '/' || p[0] == '\\');
}

std::string joinPath(const std::string& dir, const std::string& rel) {
    if (dir.empty()) return rel;
    if (isAbsPath(rel)) return rel;
    const char last = dir.back();
    if (last == '/' || last == '\\') return dir + rel;
    return dir + "/" + rel;
}

std::string absolutePath(const std::string& p) {
    if (isAbsPath(p)) return p;
    char buf[4096];
    if (!qot_getcwd(buf, sizeof(buf))) return p;
    return joinPath(buf, p);
}

std::string dirName(const std::string& p) {
    const size_t pos = p.find_last_of("/\\");
    if (pos == std::string::npos) return ".";
    if (pos == 0) return p.substr(0, 1);
    return p.substr(0, pos);
}

std::string baseName(const std::string& p) {
    const size_t pos = p.find_last_of("/\\");
    return pos == std::string::npos ? p : p.substr(pos + 1);
}

std::string stem(const std::string& p) {
    const size_t dot = p.find_last_of('.');
    if (dot == std::string::npos) return p;
    return p.substr(0, dot);
}

// 换行归一化：与 SourceFile::fromText / Python 文本模式同律（\r\n 与孤立 \r
// 都归一为 \n）。不归一的话，同一份 CRLF 检出的源在 POSIX 上内联结果每行多
// 一个 \r —— cmp_inline 实测差 78 字节（= 行数），Windows 侧因 C++ 文本模式
// 恰好等价而看不出来。
static std::string normalizeNewlines(const std::string& s) {
    if (s.find('\r') == std::string::npos) return s;
    std::string out;
    out.reserve(s.size());
    for (size_t k = 0; k < s.size(); k++) {
        if (s[k] == '\r') {
            out.push_back('\n');
            if (k + 1 < s.size() && s[k + 1] == '\n') k++;
        } else {
            out.push_back(s[k]);
        }
    }
    return out;
}

std::string readFile(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return std::string();
    std::string out;
    char buf[8192];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    std::fclose(f);
    return normalizeNewlines(out);
}

bool fileExists(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

std::vector<std::string> splitLines(const std::string& content) {
    std::vector<std::string> out;
    size_t start = 0;
    for (;;) {
        const size_t pos = content.find('\n', start);
        if (pos == std::string::npos) {
            out.push_back(content.substr(start));
            break;
        }
        out.push_back(content.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

std::string joinLines(const std::vector<std::string>& lines) {
    std::string out;
    for (size_t i = 0; i < lines.size(); i++) {
        if (i) out.push_back('\n');
        out += lines[i];
    }
    return out;
}

// `\w+_t\s+func\s+(\w+)\s*\(` 的所有名字（不跳过注释/字符串，照抄 finditer）。
void findTypedFuncs(const std::string& content, std::unordered_set<std::string>* out) {
    const size_t n = content.size();
    for (size_t i = 0; i + 2 < n; i++) {
        if (content[i] != '_' || content[i + 1] != 't') continue;
        if (i == 0 || !isWordChar((unsigned char)content[i - 1])) continue;
        size_t j = i + 2;
        if (j >= n || !isSpaceChar(content[j])) continue;
        while (j < n && isSpaceChar(content[j])) j++;
        if (j + 4 > n || content.compare(j, 4, "func") != 0) continue;
        size_t r = j + 4;
        if (r >= n || !isSpaceChar(content[r])) continue;
        while (r < n && isSpaceChar(content[r])) r++;
        const size_t b = r;
        while (r < n && isWordChar((unsigned char)content[r])) r++;
        if (r == b) continue;
        const std::string name = content.substr(b, r - b);
        while (r < n && isSpaceChar(content[r])) r++;
        if (r < n && content[r] == '(') out->insert(name);
    }
}

// 【M-MOD】显式导出清单：模块首部可写一行注解
//     @-@-@ export: f, g, h
// 有这一行 → 该模块只导出列出的符号（契约）；没有 → 保持旧行为（导出全部
// 顶层 func/var，向后兼容）。解析面故意极简（逗号/空白分隔），因为它要被
// 内联器（文本层）与 sema（AST 层）**各自**读取，两边规则必须逐字一致。
bool parseExportList(const std::string& content, std::vector<std::string>* out) {
    std::vector<std::string> lines = splitLines(content);
    for (const std::string& line : lines) {
        std::string s = pyStrip(line);
        if (!startsWith(s, "@-@-@")) continue;
        s = pyStrip(s.substr(5));
        if (!startsWith(s, "export")) continue;
        size_t p = 6;
        while (p < s.size() && isSpaceChar(s[p])) p++;
        if (p >= s.size() || s[p] != ':') continue;
        p++;
        std::string name;
        for (; p <= s.size(); p++) {
            const bool sep = p == s.size() || s[p] == ',' || s[p] == ';' ||
                             isSpaceChar(s[p]);
            if (sep) {
                if (!name.empty()) out->push_back(name);
                name.clear();
            } else {
                name.push_back(s[p]);
            }
        }
        return true;
    }
    return false;
}

// `(var|const)\s+(\w+)\s*=` 的所有名字。
void findAssignedNames(const std::string& content, const char* kw,
                       std::unordered_set<std::string>* out) {
    const size_t n = content.size();
    const size_t k = std::strlen(kw);
    for (size_t i = 0; i + k < n; i++) {
        if (content.compare(i, k, kw) != 0) continue;
        size_t j = i + k;
        if (j >= n || !isSpaceChar(content[j])) continue;
        while (j < n && isSpaceChar(content[j])) j++;
        const size_t b = j;
        while (j < n && isWordChar((unsigned char)content[j])) j++;
        if (j == b) continue;
        const std::string name = content.substr(b, j - b);
        while (j < n && isSpaceChar(content[j])) j++;
        if (j < n && content[j] == '=') out->insert(name);
    }
}

}  // namespace

void Inliner::setBasePath(const std::string& filePath) {
    basePath_ = dirName(absolutePath(filePath));
}

std::optional<std::string> Inliner::resolveQotPath(const std::string& rawName,
                                                   const std::string* currentFile) const {
    std::string moduleName = rawName;
    // strip('"').strip("'")
    while (!moduleName.empty() && moduleName.front() == '"') moduleName.erase(0, 1);
    while (!moduleName.empty() && moduleName.back() == '"') moduleName.pop_back();
    while (!moduleName.empty() && moduleName.front() == '\'') moduleName.erase(0, 1);
    while (!moduleName.empty() && moduleName.back() == '\'') moduleName.pop_back();

    if (endsWithNoCase(moduleName, ".dll")) return std::nullopt;

    std::vector<std::string> candidates;
    candidates.push_back(moduleName);
    if (!(moduleName.size() >= 4 && moduleName.compare(moduleName.size() - 4, 4, ".qot") == 0)) {
        candidates.push_back(moduleName + ".qot");
    }
    const std::vector<std::string> base = candidates;

    if (currentFile) {
        const std::string curDir = dirName(absolutePath(*currentFile));
        for (const std::string& c : base) candidates.push_back(joinPath(curDir, c));
    }
    // Python 的 candidates[:] 每轮取当时快照 → 逐轮增长
    {
        const std::vector<std::string> snap = candidates;
        if (!basePath_.empty()) {
            for (const std::string& c : snap) candidates.push_back(joinPath(basePath_, c));
        }
    }
    {
        char buf[4096];
        const std::vector<std::string> snap = candidates;
        if (qot_getcwd(buf, sizeof(buf))) {
            const std::string cwd(buf);
            for (const std::string& c : snap) candidates.push_back(joinPath(cwd, c));
        }
    }

    std::unordered_set<std::string> seen;
    for (const std::string& c : candidates) {
        if (!seen.insert(c).second) continue;
        if (!endsWithNoCase(c, ".qot")) continue;
        if (fileExists(c)) return c;
    }
    return std::nullopt;
}

std::string Inliner::processContent(const std::string& content,
                                    const std::string* currentFile) {
    // extract_require_lines：只认「整行 require "x";」
    std::vector<std::pair<std::string, int>> reqs;  // (modulePath, lineNum)
    {
        std::vector<std::string> lines = splitLines(content);
        for (size_t li = 0; li < lines.size(); li++) {
            const std::string stripped = pyStrip(lines[li]);
            if (!startsWith(stripped, "require ")) continue;
            if (stripped.empty() || stripped.back() != ';') continue;
            // require\s+["']([^"']+)["']\s*;
            size_t p = 0;
            while (p < stripped.size() && isSpaceChar(stripped[p])) p++;
            if (p + 7 > stripped.size() || stripped.compare(p, 7, "require") != 0) continue;
            p += 7;
            if (p >= stripped.size() || !isSpaceChar(stripped[p])) continue;
            while (p < stripped.size() && isSpaceChar(stripped[p])) p++;
            if (p >= stripped.size()) continue;
            const char quote = stripped[p];
            if (quote != '"' && quote != '\'') continue;
            p++;
            const size_t b = p;
            while (p < stripped.size() && stripped[p] != quote) p++;
            if (p >= stripped.size()) continue;
            const std::string name = stripped.substr(b, p - b);
            p++;
            while (p < stripped.size() && isSpaceChar(stripped[p])) p++;
            if (p >= stripped.size() || stripped[p] != ';') continue;
            reqs.emplace_back(name, (int)li + 1);
        }
    }
    if (reqs.empty()) return content;

    std::vector<std::string> lines = splitLines(content);
    for (auto it = reqs.rbegin(); it != reqs.rend(); ++it) {
        const std::string& modulePath = it->first;
        if (endsWithNoCase(modulePath, ".dll")) continue;
        auto inlined = inlineModule(modulePath, currentFile);
        if (!inlined) {
            // 与 Python inline_requires 同口径：找不到 required 文件必须响亮失败。
            // 静默跳过会让 require 指令落到中端（历史症状：LIR 自检报未知 op）。
            const std::string where =
                currentFile ? ("（来自 " + *currentFile + "）") : std::string();
            throw std::runtime_error("require 目标不存在: " + modulePath + where);
        }
        const size_t idx = (size_t)it->second - 1;
        if (idx < lines.size()) lines[idx] = *inlined;
    }
    return joinLines(lines);
}

std::optional<std::string> Inliner::inlineModule(const std::string& modulePath,
                                                 const std::string* currentFile) {
    auto resolved = resolveQotPath(modulePath, currentFile);
    if (!resolved) return std::nullopt;
    const std::string absPath = absolutePath(*resolved);

    for (const std::string& s : processingStack_) {
        if (s == absPath) {
            std::string chain;
            for (const std::string& x : processingStack_) {
                chain += x;
                chain += " -> ";
            }
            chain += absPath;
            throw std::runtime_error("循环依赖: " + chain);
        }
    }
    if (processedModules_.count(absPath)) return std::string();

    processingStack_.push_back(absPath);
    std::string processed;
    try {
        const std::string content = readFile(absPath);
        std::unordered_set<std::string> funcs;
        std::unordered_set<std::string> vars;
        findTypedFuncs(content, &funcs);
        findAssignedNames(content, "var", &vars);
        findAssignedNames(content, "const", &vars);

        const std::string modName = stem(baseName(absPath));
        std::vector<std::string> explicitExport;
        const bool hasExplicit = parseExportList(content, &explicitExport);
        if (hasExplicit) {
            // 【M-MOD】显式清单优先：模块只能通过这些名字被成员访问（契约）。
            // 清单里的名字必须真的在模块顶层声明过 —— 拼错导出名会静默
            // 变成一个"永远不可访问"的符号，这里响亮失败。
            std::unordered_set<std::string> set;
            for (const std::string& nm : explicitExport) {
                if (!funcs.count(nm) && !vars.count(nm)) {
                    throw std::runtime_error(
                        "模块 '" + modName + "' 的导出清单含有未声明的符号 '" + nm +
                        "'（@-@-@ export: 行）");
                }
                set.insert(nm);
            }
            exports_[modName] = std::move(set);
        } else if (!exports_.count(modName)) {
            std::unordered_set<std::string> all = funcs;
            all.insert(vars.begin(), vars.end());
            exports_[modName] = std::move(all);
        }
        // P6.7：模块内**函数**名 → 模块（split TU 分组用）。与 Python 同口径：
        // 只登记 `m['funcs']`（顶层变量不进 module_of），先登记为准。
        for (const std::string& nm : funcs) moduleOf_.emplace(nm, modName);
        processed = processContent(content, &absPath);
        processedModules_.insert(absPath);
    } catch (...) {
        processingStack_.pop_back();
        throw;
    }
    processingStack_.pop_back();
    return processed;
}

std::string Inliner::replaceModuleCallsMulti(const std::string& content) const {
    if (exports_.empty()) return content;
    std::string out;
    out.reserve(content.size());
    size_t i = 0;
    const size_t n = content.size();
    int state = 0;  // 0=code 1=line 2=block 3=string
    while (i < n) {
        const char c = content[i];
        const char nxt = (i + 1 < n) ? content[i + 1] : '\0';
        if (state == 0) {
            if (c == '/' && nxt == '/') {
                state = 1;
                out.push_back(c);
                i++;
                continue;
            }
            if (c == '/' && nxt == '*') {
                state = 2;
                out.push_back(c);
                i++;
                continue;
            }
            if (c == '"') {
                state = 3;
                out.push_back(c);
                i++;
                continue;
            }
            if (isWordChar((unsigned char)c)) {
                // (\w+)##(\w+)
                size_t j = i;
                while (j < n && isWordChar((unsigned char)content[j])) j++;
                if (j + 1 < n && content[j] == '#' && content[j + 1] == '#') {
                    size_t k = j + 2;
                    if (k < n && isWordChar((unsigned char)content[k])) {
                        size_t e = k;
                        while (e < n && isWordChar((unsigned char)content[e])) e++;
                        const std::string mod = content.substr(i, j - i);
                        const std::string name = content.substr(k, e - k);
                        auto ex = exports_.find(mod);
                        if (ex != exports_.end()) {
                            if (ex->second.count(name)) {
                                out += name;
                                i = e;
                                continue;
                            }
                            // 【M-MOD】模块在册但该成员不在导出面上 → 契约违约。
                            // 必须响亮失败：留原样会让 `##` 退化成 `.`（语法错），
                            // 报错文本对用户毫无指向性。
                            throw std::runtime_error(
                                "模块 '" + mod + "' 没有导出 '" + name +
                                "'（该模块的显式导出清单见 @-@-@ export: 行）");
                        }
                    }
                }
                // 普通词（或非导出成员）：原样吞掉整个词（\w 或 #）
                size_t q = i;
                while (q < n &&
                       (isWordChar((unsigned char)content[q]) || content[q] == '#')) {
                    q++;
                }
                out.append(content, i, q - i);
                i = q;
                continue;
            }
            out.push_back(c);
            i++;
            continue;
        }
        if (state == 1) {
            if (c == '\n') state = 0;
            out.push_back(c);
            i++;
            continue;
        }
        if (state == 2) {
            if (c == '*' && nxt == '/') {
                out += "*/";
                i += 2;
                state = 0;
                continue;
            }
            out.push_back(c);
            i++;
            continue;
        }
        // state == 3：字符串
        if (c == '\\') {
            out.push_back(c);
            if (i + 1 < n) {
                out.push_back(content[i + 1]);
                i += 2;
            } else {
                i++;
            }
            continue;
        }
        if (c == '"') state = 0;
        out.push_back(c);
        i++;
    }
    return out;
}

std::string Inliner::inlineFile(const std::string& filePath) {
    setBasePath(filePath);
    processedModules_.clear();
    processingStack_.clear();
    exports_.clear();

    const std::string content = readFile(filePath);
    std::string processed = processContent(content, &filePath);
    // 【S2 · 去 hoist】顶层函数不再物理前置（旧 hoistTopLevelFuncs 已删除）。
    // 前向调用由 Sema 的签名表 + AOT 的编译期符号绑定承担；合并单元保持
    // 源文件书写顺序 —— 模块顶层 var 因此在函数声明之前就位，函数体读
    // 模块 var 不再触发"变量未定义"。
    processed = replaceModuleCallsMulti(processed);
    return processed;
}

}  // namespace qotc
