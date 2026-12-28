// QOT-MIR 二进制模块接口（.qmod）与两级内容哈希缓存实现（设计 §7.1 / §7.3）。
#include "qot/qmod.h"
#include "qotc/common.h"
#include "qotc/parser.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#include <direct.h>
#define qm_getcwd _getcwd
#else
#include <unistd.h>
#define qm_getcwd getcwd
#endif

namespace qotc {
namespace {

constexpr uint32_t kQmodMagic = 0x4D444F51;  // "QMOD" little-endian
constexpr uint32_t kFormatVer = 1;
constexpr uint32_t kCompilerFingerprint = 0x514F544Du ^ 0x20261228u;

void putU8(std::vector<uint8_t>& b, uint8_t v) { b.push_back(v); }
void putU16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back((uint8_t)v); b.push_back((uint8_t)(v >> 8));
}
void putU32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back((uint8_t)(v >> (8 * i)));
}
void putU64(std::vector<uint8_t>& b, uint64_t v) {
    for (int i = 0; i < 8; ++i) b.push_back((uint8_t)(v >> (8 * i)));
}
void putStr(std::vector<uint8_t>& b, const std::string& s) {
    putU32(b, (uint32_t)s.size());
    b.insert(b.end(), s.begin(), s.end());
}

struct Reader {
    const std::vector<uint8_t>& b;
    size_t pos = 0;
    bool ok = true;
    uint8_t u8() {
        if (pos + 1 > b.size()) { ok = false; return 0; }
        return b[pos++];
    }
    uint16_t u16() {
        if (pos + 2 > b.size()) { ok = false; return 0; }
        uint16_t v = (uint16_t)(b[pos] | (b[pos + 1] << 8)); pos += 2; return v;
    }
    uint32_t u32() {
        if (pos + 4 > b.size()) { ok = false; return 0; }
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= (uint32_t)b[pos + i] << (8 * i);
        pos += 4; return v;
    }
    uint64_t u64() {
        if (pos + 8 > b.size()) { ok = false; return 0; }
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= (uint64_t)b[pos + i] << (8 * i);
        pos += 8; return v;
    }
    std::string str() {
        uint32_t n = u32();
        if (!ok || pos + n > b.size()) { ok = false; return {}; }
        std::string s((const char*)b.data() + pos, n);
        pos += n;
        return s;
    }
};

void putSlot(std::vector<uint8_t>& b, const Slot& s) {
    putU8(b, (uint8_t)s.tag);
    uint64_t bits = 0;
    if (s.tag == Slot::Tag::Int || s.tag == Slot::Tag::Bool)
        bits = (uint64_t)s.ival;
    else if (s.tag == Slot::Tag::Float)
        std::memcpy(&bits, &s.fval, 8);
    else
        bits = s.idx;
    putU64(b, bits);
}

Slot getSlot(Reader& r) {
    Slot s;
    s.tag = (Slot::Tag)r.u8();
    uint64_t bits = r.u64();
    if (s.tag == Slot::Tag::Int || s.tag == Slot::Tag::Bool)
        s.ival = (int64_t)bits;
    else if (s.tag == Slot::Tag::Float)
        std::memcpy(&s.fval, &bits, 8);
    else
        s.idx = (uint32_t)bits;
    if (s.tag > Slot::Tag::Null) r.ok = false;
    return s;
}

bool endsWithNoCase(const std::string& s, const char* p) {
    const size_t n = std::strlen(p);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i)
        if (std::tolower((unsigned char)s[s.size() - n + i]) !=
            std::tolower((unsigned char)p[i])) return false;
    return true;
}
std::string joinPath(const std::string& dir, const std::string& rel) {
    if (dir.empty()) return rel;
    if (!rel.empty() && (rel[0] == '/' || rel[0] == '\\' ||
                         (rel.size() >= 2 && std::isalpha((unsigned char)rel[0]) && rel[1] == ':')))
        return rel;
    return dir.back() == '/' || dir.back() == '\\' ? dir + rel : dir + "/" + rel;
}
std::string absolutePath(const std::string& p) {
    if (!p.empty() && (p[0] == '/' || p[0] == '\\' ||
                       (p.size() >= 2 && std::isalpha((unsigned char)p[0]) && p[1] == ':')))
        return p;
    char buf[4096];
    if (!qm_getcwd(buf, sizeof(buf))) return p;
    return joinPath(buf, p);
}
std::string dirName(const std::string& p) {
    const size_t pos = p.find_last_of("/\\");
    return pos == std::string::npos ? "." : (pos == 0 ? p.substr(0, 1) : p.substr(0, pos));
}
std::string stem(const std::string& p) {
    const size_t slash = p.find_last_of("/\\");
    const size_t base = slash == std::string::npos ? 0 : slash + 1;
    const size_t dot = p.find_last_of('.');
    return (dot == std::string::npos || dot < base) ? p.substr(base) : p.substr(base, dot - base);
}
std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
bool writeFile(const std::string& path, const std::vector<uint8_t>& data) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write((const char*)data.data(), (std::streamsize)data.size());
    return f.good();
}
std::string hex64(uint64_t v) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)v);
    return buf;
}
std::string mangleSymbol(uint64_t module_id, const std::string& name) {
    return "__qm_" + hex64(module_id & 0xFFFFFFFFULL) + "_" + name;
}

std::mutex g_depHashMutex;
std::unordered_set<uint64_t> g_depIfaceHashes;
void recordDepInterfaceHash(uint64_t h) {
    std::lock_guard<std::mutex> lk(g_depHashMutex);
    g_depIfaceHashes.insert(h);
}

// 收集模块顶层导出符号（函数 / 常量 / 变量 / 类）。
std::vector<std::string> collectExports(const Ast& ast, uint32_t root) {
    std::vector<std::string> out;
    const Node& rn = ast.nodeAt(root);
    if (rn.f[0].tag != Slot::Tag::List) return out;
    for (const Slot& st : ast.listAt(rn.f[0].idx)) {
        if (st.tag != Slot::Tag::Node) continue;
        const Node& n = ast.nodeAt(st.idx);
        int nameIdx = -1;
        switch (n.kind) {
            case NodeKind::FuncDeclaration:
            case NodeKind::TypedFuncDeclaration: nameIdx = 1; break;
            case NodeKind::VarDeclaration:
            case NodeKind::ConstDeclaration:
            case NodeKind::ArrayDeclaration:
            case NodeKind::DictDeclaration: nameIdx = 0; break;
            case NodeKind::TypedVarDeclaration: nameIdx = 1; break;
            case NodeKind::ClassDeclaration: nameIdx = 0; break;
            default: break;
        }
        if (nameIdx >= 0 && nameIdx < 6 && n.f[nameIdx].tag == Slot::Tag::Str)
            out.push_back(ast.strAt(n.f[nameIdx].idx));
    }
    return out;
}

// 遍历所有节点/列表的 Str 槽，按 rename 表改写字符串池条目 id（保持字符串池稳定）。
// 把 `mod##name` / `mod::name` 形式的静态模块调用节点改写为普通函数调用 + mangle 名。
void rewriteStaticCalls(Ast& ast,
                        const std::unordered_map<std::string, std::string>& globalMangle) {
    auto staticToFunc = [&](Node& n) -> bool {
        if (n.kind != NodeKind::StaticMethodCall || n.f[1].tag != Slot::Tag::Str)
            return false;
        std::string modName;
        if (n.f[0].tag == Slot::Tag::Str) {
            modName = ast.strAt(n.f[0].idx);
        } else if (n.f[0].tag == Slot::Tag::Node) {
            const Node& id = ast.nodeAt(n.f[0].idx);
            if (id.kind == NodeKind::Identifier && id.f[0].tag == Slot::Tag::Str)
                modName = ast.strAt(id.f[0].idx);
        }
        if (modName.empty()) return false;
        const std::string key = modName + "##" + ast.strAt(n.f[1].idx);
        auto it = globalMangle.find(key);
        if (it == globalMangle.end()) return false;
        Slot args = n.f[2];
        n.kind = NodeKind::FunctionCall;
        n.nfields = (uint8_t)kindFieldCount(NodeKind::FunctionCall);
        n.f[0] = Slot::ofStr(ast.intern(it->second));
        n.f[1] = args;
        for (int k = 2; k < 6; ++k) n.f[k] = Slot::null();
        return true;
    };
    for (uint32_t ni = 0; ni < (uint32_t)ast.nodeCount(); ++ni) {
        Node& n = ast.nodeAt(ni);
        if (n.kind == NodeKind::StaticMethodCall) {
            staticToFunc(n);
        } else if (n.kind == NodeKind::StaticMethodCallStatement &&
                   n.f[0].tag == Slot::Tag::Node) {
            if (staticToFunc(ast.nodeAt(n.f[0].idx))) {
                n.kind = NodeKind::FunctionCallStatement;
                n.nfields = (uint8_t)kindFieldCount(NodeKind::FunctionCallStatement);
            }
        }
    }
}

void remapStringSlots(Ast& ast, const std::unordered_map<uint32_t, uint32_t>& idmap) {
    for (uint32_t ni = 0; ni < (uint32_t)ast.nodeCount(); ++ni) {
        Node& n = ast.nodeAt(ni);
        for (int k = 0; k < 6; ++k) {
            if (n.f[k].tag == Slot::Tag::Str) {
                auto it = idmap.find(n.f[k].idx);
                if (it != idmap.end()) n.f[k].idx = it->second;
            }
        }
    }
    // 列表池通过 const 引用暴露；由 mergeAst 在插入列表前完成槽改写。
}

// 模块导出符号的作用域感知改名：只改模块顶层声明名与未被局部/形参遮蔽的引用，
// 绝不误改与导出同名的形参/局部变量（如 std.qrcode 的 `text` 形参与导出函数）。
namespace {
void collectLocalNames(const Ast& ast, const std::vector<Slot>& stmts,
                       std::unordered_set<std::string>& out) {
    for (const Slot& st : stmts) {
        if (st.tag != Slot::Tag::Node) continue;
        const Node& n = ast.nodeAt(st.idx);
        switch (n.kind) {
            case NodeKind::VarDeclaration:
            case NodeKind::ConstDeclaration:
            case NodeKind::ArrayDeclaration:
            case NodeKind::DictDeclaration:
                if (n.f[0].tag == Slot::Tag::Str) out.insert(ast.strAt(n.f[0].idx));
                break;
            case NodeKind::TypedVarDeclaration:
                if (n.f[1].tag == Slot::Tag::Str) out.insert(ast.strAt(n.f[1].idx));
                break;
            case NodeKind::ForStatement:
                if (n.f[0].tag == Slot::Tag::Str) out.insert(ast.strAt(n.f[0].idx));
                if (n.f[2].tag == Slot::Tag::List) collectLocalNames(ast, ast.listAt(n.f[2].idx), out);
                break;
            case NodeKind::IfStatement:
                if (n.f[1].tag == Slot::Tag::List) collectLocalNames(ast, ast.listAt(n.f[1].idx), out);
                if (n.f[2].tag == Slot::Tag::List) {
                    for (const Slot& es : ast.listAt(n.f[2].idx)) {
                        if (es.tag != Slot::Tag::Node) continue;
                        const Node& en = ast.nodeAt(es.idx);
                        if (en.f[1].tag == Slot::Tag::List)
                            collectLocalNames(ast, ast.listAt(en.f[1].idx), out);
                    }
                }
                if (n.f[3].tag == Slot::Tag::Node) {
                    const Node& el = ast.nodeAt(n.f[3].idx);
                    if (el.kind == NodeKind::ElseClause && el.f[0].tag == Slot::Tag::List)
                        collectLocalNames(ast, ast.listAt(el.f[0].idx), out);
                }
                break;
            case NodeKind::WhileStatement:
                if (n.f[1].tag == Slot::Tag::List) collectLocalNames(ast, ast.listAt(n.f[1].idx), out);
                break;
            case NodeKind::TryStatement:
            case NodeKind::TryFinallyStatement:
                if (n.f[0].tag == Slot::Tag::List) collectLocalNames(ast, ast.listAt(n.f[0].idx), out);
                if (n.f[1].tag == Slot::Tag::Str) out.insert(ast.strAt(n.f[1].idx));
                if (n.f[2].tag == Slot::Tag::List) collectLocalNames(ast, ast.listAt(n.f[2].idx), out);
                if (n.kind == NodeKind::TryFinallyStatement && n.f[3].tag == Slot::Tag::List)
                    collectLocalNames(ast, ast.listAt(n.f[3].idx), out);
                break;
            case NodeKind::FuncDeclaration:
                if (n.f[1].tag == Slot::Tag::Str) out.insert(ast.strAt(n.f[1].idx));
                break;
            case NodeKind::TypedFuncDeclaration:
                if (n.f[1].tag == Slot::Tag::Str) out.insert(ast.strAt(n.f[1].idx));
                break;
            default:
                break;
        }
    }
}

struct ExportRenamer {
    Ast& ast;
    const std::unordered_map<std::string, std::string>& ren;

    void renSlot(Slot& s, const std::unordered_set<std::string>& shadow) {
        if (s.tag != Slot::Tag::Str) return;
        const std::string& name = ast.strAt(s.idx);
        if (shadow.count(name)) return;
        auto it = ren.find(name);
        if (it == ren.end()) return;
        s.idx = ast.intern(it->second);
    }

    void walkExpr(uint32_t nodeId, const std::unordered_set<std::string>& shadow) {
        if (!nodeId || nodeId >= ast.nodeCount()) return;
        Node& n = ast.nodeAt(nodeId);
        switch (n.kind) {
            case NodeKind::Literal:
            case NodeKind::Annotation:
                return;
            case NodeKind::Identifier:
                renSlot(n.f[0], shadow);
                return;
            case NodeKind::Parenthesized:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                return;
            case NodeKind::BinaryOp:
                if (n.f[1].tag == Slot::Tag::Node) walkExpr(n.f[1].idx, shadow);
                if (n.f[2].tag == Slot::Tag::Node) walkExpr(n.f[2].idx, shadow);
                return;
            case NodeKind::UnaryOp:
                if (n.f[1].tag == Slot::Tag::Node) walkExpr(n.f[1].idx, shadow);
                return;
            case NodeKind::TernaryExpr:
                for (int k = 0; k < 3; ++k)
                    if (n.f[k].tag == Slot::Tag::Node) walkExpr(n.f[k].idx, shadow);
                return;
            case NodeKind::FunctionCall:
                renSlot(n.f[0], shadow);
                if (n.f[1].tag == Slot::Tag::List)
                    for (const Slot& a : ast.listAt(n.f[1].idx))
                        if (a.tag == Slot::Tag::Node) walkExpr(a.idx, shadow);
                return;
            case NodeKind::MethodCall:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                if (n.f[2].tag == Slot::Tag::List)
                    for (const Slot& a : ast.listAt(n.f[2].idx))
                        if (a.tag == Slot::Tag::Node) walkExpr(a.idx, shadow);
                return;
            case NodeKind::StaticMethodCall:
                if (n.f[2].tag == Slot::Tag::List)
                    for (const Slot& a : ast.listAt(n.f[2].idx))
                        if (a.tag == Slot::Tag::Node) walkExpr(a.idx, shadow);
                return;
            case NodeKind::FieldAccess:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                return;
            case NodeKind::Array:
            case NodeKind::Dict:
                if (n.f[0].tag == Slot::Tag::List)
                    for (const Slot& a : ast.listAt(n.f[0].idx))
                        if (a.tag == Slot::Tag::Node) walkExpr(a.idx, shadow);
                return;
            case NodeKind::DictEntry:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                if (n.f[1].tag == Slot::Tag::Node) walkExpr(n.f[1].idx, shadow);
                return;
            case NodeKind::ArrayIndex:
                renSlot(n.f[0], shadow);
                if (n.f[1].tag == Slot::Tag::Node) walkExpr(n.f[1].idx, shadow);
                return;
            case NodeKind::ArrayIndexChain:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                if (n.f[1].tag == Slot::Tag::Node) walkExpr(n.f[1].idx, shadow);
                return;
            case NodeKind::LambdaExpr: {
                std::unordered_set<std::string> child = shadow;
                if (n.f[0].tag == Slot::Tag::List)
                    for (const Slot& p : ast.listAt(n.f[0].idx))
                        if (p.tag == Slot::Tag::Str) child.insert(ast.strAt(p.idx));
                if (n.f[1].tag == Slot::Tag::Node) walkExpr(n.f[1].idx, child);
                return;
            }
            case NodeKind::FunctionCallStatement:
            case NodeKind::MethodCallStatement:
            case NodeKind::StaticMethodCallStatement:
            case NodeKind::MacroCallStatement:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                return;
            default:
                return;
        }
    }

    void walkStmt(uint32_t nodeId, const std::unordered_set<std::string>& shadow) {
        if (!nodeId || nodeId >= ast.nodeCount()) return;
        Node& n = ast.nodeAt(nodeId);
        auto walkBlock = [&](const Slot& listSlot, const std::unordered_set<std::string>& sh) {
            if (listSlot.tag != Slot::Tag::List) return;
            for (const Slot& st : ast.listAt(listSlot.idx))
                if (st.tag == Slot::Tag::Node) walkStmt(st.idx, sh);
        };
        switch (n.kind) {
            case NodeKind::Annotation:
                return;
            case NodeKind::VarDeclaration:
            case NodeKind::ConstDeclaration:
                renSlot(n.f[0], shadow);
                if (n.f[1].tag == Slot::Tag::Node) walkExpr(n.f[1].idx, shadow);
                return;
            case NodeKind::ArrayDeclaration:
            case NodeKind::DictDeclaration:
                renSlot(n.f[0], shadow);
                if (n.f[1].tag == Slot::Tag::List)
                    for (const Slot& a : ast.listAt(n.f[1].idx))
                        if (a.tag == Slot::Tag::Node) walkExpr(a.idx, shadow);
                return;
            case NodeKind::TypedVarDeclaration:
                renSlot(n.f[1], shadow);
                if (n.f[2].tag == Slot::Tag::Node) walkExpr(n.f[2].idx, shadow);
                return;
            case NodeKind::Assignment:
                renSlot(n.f[0], shadow);
                if (n.f[1].tag == Slot::Tag::Node) walkExpr(n.f[1].idx, shadow);
                return;
            case NodeKind::FunctionCallStatement:
            case NodeKind::MethodCallStatement:
            case NodeKind::StaticMethodCallStatement:
            case NodeKind::MacroCallStatement:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                return;
            case NodeKind::ArrayAssignment:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                if (n.f[1].tag == Slot::Tag::Node) walkExpr(n.f[1].idx, shadow);
                return;
            case NodeKind::FieldAssignment:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                if (n.f[2].tag == Slot::Tag::Node) walkExpr(n.f[2].idx, shadow);
                return;
            case NodeKind::ReturnStatement:
            case NodeKind::ThrowStatement:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                return;
            case NodeKind::IfStatement:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                walkBlock(n.f[1], shadow);
                if (n.f[2].tag == Slot::Tag::List) {
                    for (const Slot& es : ast.listAt(n.f[2].idx)) {
                        if (es.tag != Slot::Tag::Node) continue;
                        Node& en = ast.nodeAt(es.idx);
                        if (en.f[0].tag == Slot::Tag::Node) walkExpr(en.f[0].idx, shadow);
                        walkBlock(en.f[1], shadow);
                    }
                }
                if (n.f[3].tag == Slot::Tag::Node) {
                    Node& el = ast.nodeAt(n.f[3].idx);
                    if (el.kind == NodeKind::ElseClause) walkBlock(el.f[0], shadow);
                }
                return;
            case NodeKind::WhileStatement:
                if (n.f[0].tag == Slot::Tag::Node) walkExpr(n.f[0].idx, shadow);
                walkBlock(n.f[1], shadow);
                return;
            case NodeKind::ForStatement:
                if (n.f[1].tag == Slot::Tag::Node) walkExpr(n.f[1].idx, shadow);
                walkBlock(n.f[2], shadow);
                return;
            case NodeKind::TryStatement:
            case NodeKind::TryFinallyStatement:
                walkBlock(n.f[0], shadow);
                walkBlock(n.f[2], shadow);
                if (n.kind == NodeKind::TryFinallyStatement) walkBlock(n.f[3], shadow);
                return;
            case NodeKind::FuncDeclaration:
            case NodeKind::TypedFuncDeclaration: {
                renSlot(n.f[1], shadow);
                std::unordered_set<std::string> child = shadow;
                const Slot& params = (n.kind == NodeKind::TypedFuncDeclaration) ? n.f[3] : n.f[2];
                if (params.tag == Slot::Tag::List)
                    for (const Slot& p : ast.listAt(params.idx))
                        if (p.tag == Slot::Tag::Str) child.insert(ast.strAt(p.idx));
                const Slot& body = (n.kind == NodeKind::TypedFuncDeclaration) ? n.f[5] : n.f[3];
                if (body.tag == Slot::Tag::List) {
                    collectLocalNames(ast, ast.listAt(body.idx), child);
                    for (const Slot& st : ast.listAt(body.idx))
                        if (st.tag == Slot::Tag::Node) walkStmt(st.idx, child);
                }
                return;
            }
            case NodeKind::ClassDeclaration: {
                renSlot(n.f[0], shadow);
                if (n.f[1].tag != Slot::Tag::List) return;
                for (const Slot& ms : ast.listAt(n.f[1].idx)) {
                    if (ms.tag != Slot::Tag::Node) continue;
                    Node& m = ast.nodeAt(ms.idx);
                    if (m.kind == NodeKind::Field) {
                        if (m.f[1].tag == Slot::Tag::Node) walkExpr(m.f[1].idx, shadow);
                    } else if (m.kind == NodeKind::Method) {
                        std::unordered_set<std::string> child = shadow;
                        if (m.f[2].tag == Slot::Tag::List)
                            for (const Slot& p : ast.listAt(m.f[2].idx))
                                if (p.tag == Slot::Tag::Str) child.insert(ast.strAt(p.idx));
                        const Slot& body = m.f[3];
                        if (body.tag == Slot::Tag::List) {
                            collectLocalNames(ast, ast.listAt(body.idx), child);
                            for (const Slot& st : ast.listAt(body.idx))
                                if (st.tag == Slot::Tag::Node) walkStmt(st.idx, child);
                        }
                    }
                }
                return;
            }
            default:
                return;
        }
    }
};
}  // namespace

void renameModuleExportsScopeAware(Ast& ast, uint32_t root,
                                   const std::unordered_map<std::string, std::string>& ren) {
    if (ren.empty()) return;
    if (root >= ast.nodeCount()) return;
    ExportRenamer rr{ast, ren};
    Node& rn = ast.nodeAt(root);
    if (rn.f[0].tag != Slot::Tag::List) return;
    std::unordered_set<std::string> shadow;
    for (const Slot& st : ast.listAt(rn.f[0].idx))
        if (st.tag == Slot::Tag::Node) rr.walkStmt(st.idx, shadow);
}

// 把 src 的 AST 池并入 dst，返回各池的偏移；src 的 Str 槽按 strRemap 重映射。
struct PoolOffsets { uint32_t nodes, lists, strings; };

PoolOffsets mergeAst(Ast& dst, const Ast& src,
                     const std::unordered_map<uint32_t, uint32_t>& strRemap = {}) {
    PoolOffsets off{(uint32_t)dst.nodeCount(), (uint32_t)dst.listCount(),
                    (uint32_t)dst.stringCount()};
    for (uint32_t si = 0; si < (uint32_t)src.stringCount(); ++si) {
        auto it = strRemap.find(si);
        dst.appendString(it == strRemap.end() ? src.strAt(si) : src.strAt(it->second));
    }
    auto mapSlot = [&](Slot s) {
        if (s.tag == Slot::Tag::Str) {
            auto it = strRemap.find(s.idx);
            s.idx = off.strings + (it == strRemap.end() ? s.idx : it->second);
        } else if (s.tag == Slot::Tag::Node) {
            s.idx += off.nodes;
        } else if (s.tag == Slot::Tag::List) {
            s.idx += off.lists;
        }
        return s;
    };
    for (uint32_t li = 0; li < (uint32_t)src.listCount(); ++li) {
        std::vector<Slot> items;
        items.reserve(src.listAt(li).size());
        for (const Slot& s : src.listAt(li)) items.push_back(mapSlot(s));
        dst.list(std::move(items));
    }
    for (uint32_t ni = 0; ni < (uint32_t)src.nodeCount(); ++ni) {
        const Node& sn = src.nodeAt(ni);
        uint32_t id = dst.add(sn.kind, sn.line);
        for (int k = 0; k < 6; ++k) {
            Slot ms = mapSlot(sn.f[k]);
            if (k < (int)sn.nfields) dst.set(id, k, ms);
            else dst.setShadow(id, k, ms);
        }
    }
    return off;
}

struct ModRec {
    Ast ast;
    uint32_t root = 0;
    std::string abs;
    std::string stemName;
    uint64_t module_id = 0;
    uint64_t interface_hash = 0;
    std::vector<std::string> exports;
    std::vector<std::pair<std::string, int>> reqs;  // raw require 名 -> 依赖模块下标
};

struct Loader {
    std::string mainPath;
    QmodError* err = nullptr;
    std::vector<std::string> stack;
    std::vector<ModRec> mods;
    std::unordered_map<std::string, int> pathIndex;

    bool fail(const std::string& msg) {
        if (err) err->message = msg;
        return false;
    }

    // 递归加载模块（依赖先加载），返回 mods 下标；-1 = 失败。
    int loadRec(const std::string& rawName, const std::string& currentFile) {
        const std::string resolved = qmodResolvePath(rawName, currentFile);
        if (resolved.empty()) {
            fail("require 目标不存在: " + rawName + "（来自 " + currentFile + "）");
            return -1;
        }
        const std::string abs = absolutePath(resolved);
        {
            auto pi = pathIndex.find(abs);
            if (pi != pathIndex.end()) return pi->second;
        }
        for (const std::string& s : stack) {
            if (s == abs) {
                fail("循环依赖: " + abs);
                return -1;
            }
        }
        const std::string srcText = readFile(abs);
        if (srcText.empty()) {
            fail("require 目标为空或不可读: " + abs);
            return -1;
        }
        const uint64_t srcHash = qmodHashBytes(srcText.data(), srcText.size());
        const uint64_t moduleId = qmodHashString(abs);

        SourceFile sf;
        if (!sf.load(abs, nullptr)) {
            fail("无法读取模块: " + abs);
            return -1;
        }
        Ast raw;
        Parser parser(sf, &raw);
        uint32_t rawRoot = 0;
        try {
            rawRoot = parser.parseProgram();
        } catch (const std::exception& e) {
            fail("模块解析失败 " + abs + ": " + e.what());
            return -1;
        }
        if (rawRoot >= raw.nodeCount() || raw.nodeAt(rawRoot).f[0].tag != Slot::Tag::List) {
            fail("模块 AST 格式错误: " + abs);
            return -1;
        }

        stack.push_back(abs);
        std::vector<std::string> depRawNames;
        std::vector<int> depIdx;
        std::vector<uint64_t> depHashes;
        bool ok = true;
        for (const Slot& st : raw.listAt(raw.nodeAt(rawRoot).f[0].idx)) {
            if (st.tag != Slot::Tag::Node) continue;
            const Node& n = raw.nodeAt(st.idx);
            if (n.kind == NodeKind::RequireStatement && n.f[0].tag == Slot::Tag::Str) {
                const std::string req = raw.strAt(n.f[0].idx);
                const int di = loadRec(req, abs);
                if (di < 0) {
                    ok = false;
                    break;
                }
                depRawNames.push_back(req);
                depIdx.push_back(di);
                depHashes.push_back(mods[static_cast<size_t>(di)].interface_hash);
            }
        }
        stack.pop_back();
        if (!ok) return -1;

        const std::string key = qmodModuleKey(hex64(srcHash), depHashes, kCompilerFingerprint);
        const std::string cachePath = qmodCacheRoot() + "/qmod/" + key + ".qmod";
        QmodData data;
        if (!qmodRead(cachePath, &data, nullptr) || data.source_hash != srcHash ||
            data.format_ver != kFormatVer || data.compiler_fingerprint != kCompilerFingerprint ||
            data.dep_hashes != depHashes) {
            data = QmodData{};
            data.format_ver = kFormatVer;
            data.compiler_fingerprint = kCompilerFingerprint;
            data.module_id = moduleId;
            data.source_hash = srcHash;
            data.dep_hashes = depHashes;
            data.exports = collectExports(raw, rawRoot);
            uint64_t ih = srcHash ^ (moduleId << 1);
            for (const auto& x : data.dep_hashes) ih = ih * 1099511628211ULL ^ x;
            for (const auto& e : data.exports) ih = ih * 1099511628211ULL ^ qmodHashString(e);
            data.interface_hash = ih;
            data.ast_root = rawRoot;
            data.ast_bytes = qmodSerializeAst(raw, rawRoot);
            QmodError we;
            if (!qmodWrite(cachePath, data, &we)) {
                fail("写入 .qmod 缓存失败: " + we.message);
                return -1;
            }
        }

        recordDepInterfaceHash(data.interface_hash);

        ModRec rec;
        rec.abs = abs;
        rec.stemName = stem(abs);
        rec.module_id = data.module_id;
        rec.interface_hash = data.interface_hash;
        rec.exports = data.exports;
        QmodError de;
        if (!qmodDeserializeAst(data.ast_bytes, rec.ast, &rec.root, &de)) {
            fail(de.message.empty() ? "反序列化 .qmod 失败: " + abs : de.message);
            return -1;
        }
        for (size_t k = 0; k < depIdx.size(); ++k)
            rec.reqs.emplace_back(depRawNames[k], depIdx[k]);
        const int idx = static_cast<int>(mods.size());
        mods.push_back(std::move(rec));
        pathIndex[abs] = idx;
        return idx;
    }
};

}  // namespace

uint64_t qmodHashBytes(const void* data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}
uint64_t qmodHashString(const std::string& s) { return qmodHashBytes(s.data(), s.size()); }

std::string qmodResolvePath(const std::string& rawName, const std::string& currentFile) {
    std::string name = rawName;
    while (!name.empty() && (name.front() == '"' || name.front() == '\'')) name.erase(0, 1);
    while (!name.empty() && (name.back() == '"' || name.back() == '\'')) name.pop_back();
    if (endsWithNoCase(name, ".dll")) return {};
    std::vector<std::string> cands = {name};
    if (!endsWithNoCase(name, ".qot")) cands.push_back(name + ".qot");
    const std::vector<std::string> base = cands;
    if (!currentFile.empty()) {
        const std::string dir = dirName(absolutePath(currentFile));
        for (const auto& c : base) cands.push_back(joinPath(dir, c));
    }
    {
        char buf[4096];
        if (qm_getcwd(buf, sizeof(buf))) {
            for (const auto& c : base) cands.push_back(joinPath(buf, c));
        }
    }
    std::unordered_set<std::string> seen;
    for (const auto& c : cands) {
        if (!endsWithNoCase(c, ".qot") || !seen.insert(c).second) continue;
        std::error_code ec;
        if (std::filesystem::is_regular_file(c, ec)) return c;
    }
    return {};
}

std::vector<uint8_t> qmodSerializeAst(const Ast& ast, uint32_t root) {
    std::vector<uint8_t> b;
    putU32(b, (uint32_t)ast.nodeCount());
    putU32(b, (uint32_t)ast.listCount());
    putU32(b, (uint32_t)ast.stringCount());
    putU32(b, root);
    for (uint32_t i = 0; i < (uint32_t)ast.stringCount(); ++i) putStr(b, ast.strAt(i));
    for (uint32_t i = 0; i < (uint32_t)ast.listCount(); ++i) {
        const auto& l = ast.listAt(i);
        putU32(b, (uint32_t)l.size());
        for (const Slot& s : l) putSlot(b, s);
    }
    for (uint32_t i = 0; i < (uint32_t)ast.nodeCount(); ++i) {
        const Node& n = ast.nodeAt(i);
        putU16(b, (uint16_t)n.kind);
        putU8(b, n.nfields);
        putU32(b, n.line);
        for (int k = 0; k < 6; ++k) putSlot(b, n.f[k]);
    }
    return b;
}

bool qmodDeserializeAst(const std::vector<uint8_t>& bytes, Ast& out, uint32_t* root,
                        QmodError* err) {
    Reader r{bytes};
    const uint32_t nn = r.u32(), nl = r.u32(), ns = r.u32();
    const uint32_t rt = r.u32();
    if (!r.ok || nn > 1000000 || nl > 1000000 || ns > 1000000) {
        if (err) err->message = ".qmod AST 头非法";
        return false;
    }
    Ast tmp;
    for (uint32_t i = 0; i < ns; ++i) {
        if (!r.ok) break;
        tmp.appendString(r.str());
    }
    for (uint32_t i = 0; i < nl; ++i) {
        if (!r.ok) break;
        uint32_t n = r.u32();
        std::vector<Slot> items;
        for (uint32_t k = 0; k < n && r.ok; ++k) items.push_back(getSlot(r));
        tmp.list(std::move(items));
    }
    for (uint32_t i = 0; i < nn; ++i) {
        if (!r.ok) break;
        uint16_t kind = r.u16();
        uint8_t nf = r.u8();
        uint32_t line = r.u32();
        if (kind >= (uint16_t)NodeKind::KindCount) { r.ok = false; break; }
        uint32_t id = tmp.add((NodeKind)kind, line);
        (void)nf;
        for (int k = 0; k < 6 && r.ok; ++k) {
            Slot s = getSlot(r);
            if (k < (int)tmp.nodeAt(id).nfields) tmp.set(id, k, s);
            else tmp.setShadow(id, k, s);
        }
    }
    if (!r.ok || rt >= tmp.nodeCount()) {
        if (err) err->message = ".qmod AST 体损坏";
        return false;
    }
    out = std::move(tmp);
    if (root) *root = rt;
    return true;
}

bool qmodWrite(const std::string& path, const QmodData& data, QmodError* err) {
    std::vector<uint8_t> b;
    putU32(b, kQmodMagic);
    putU32(b, data.format_ver);
    putU32(b, data.compiler_fingerprint);
    putU32(b, 0);  // target = 0 (generic AST)
    putU64(b, data.module_id);
    putU64(b, data.source_hash);
    putU64(b, data.interface_hash);
    putU32(b, (uint32_t)data.dep_hashes.size());
    for (uint64_t d : data.dep_hashes) putU64(b, d);
    putU32(b, (uint32_t)data.exports.size());
    for (const auto& e : data.exports) putStr(b, e);
    putU32(b, (uint32_t)data.ast_bytes.size());
    b.insert(b.end(), data.ast_bytes.begin(), data.ast_bytes.end());
    putU32(b, data.ast_root);
    if (!writeFile(path, b)) {
        if (err) err->message = "无法写入 " + path;
        return false;
    }
    return true;
}

bool qmodRead(const std::string& path, QmodData* data, QmodError* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    Reader r{b};
    if (r.u32() != kQmodMagic) {
        if (err) err->message = ".qmod magic 不匹配: " + path;
        return false;
    }
    QmodData d;
    d.format_ver = r.u32();
    d.compiler_fingerprint = r.u32();
    (void)r.u32();  // target
    d.module_id = r.u64();
    d.source_hash = r.u64();
    d.interface_hash = r.u64();
    uint32_t nd = r.u32();
    for (uint32_t i = 0; i < nd && r.ok; ++i) d.dep_hashes.push_back(r.u64());
    uint32_t ne = r.u32();
    for (uint32_t i = 0; i < ne && r.ok; ++i) d.exports.push_back(r.str());
    uint32_t nb = r.u32();
    if (!r.ok || nb > b.size() || r.pos + nb + 4 > b.size()) return false;
    d.ast_bytes.assign(b.begin() + r.pos, b.begin() + r.pos + nb);
    r.pos += nb;
    d.ast_root = r.u32();
    if (!r.ok || d.format_ver != kFormatVer) return false;
    *data = std::move(d);
    return true;
}

std::string qmodCacheRoot() {
    const char* env = std::getenv("QOT_CACHE_DIR");
    std::string base = env && *env ? env : [] {
#ifdef _WIN32
        const char* h = std::getenv("USERPROFILE");
        return std::string(h ? h : ".") + "/.qot/cache";
#else
        const char* h = std::getenv("HOME");
        return std::string(h ? h : ".") + "/.qot/cache";
#endif
    }();
    return base + "/qotc/v2";
}

std::string qmodModuleKey(const std::string& source_hash_hex,
                          const std::vector<uint64_t>& dep_hashes,
                          uint32_t compiler_fingerprint) {
    uint64_t h = qmodHashString(source_hash_hex) ^ ((uint64_t)compiler_fingerprint << 32);
    for (uint64_t d : dep_hashes) h = h * 1099511628211ULL ^ d;
    return source_hash_hex + "-" + hex64(h);
}

uint64_t qmodFuncKey(uint64_t func_mir_hash, uint64_t dep_interface_hash) {
    return qmodHashBytes(&func_mir_hash, sizeof(func_mir_hash)) ^ (dep_interface_hash * 1099511628211ULL);
}

uint64_t qmodDepInterfaceHash() {
    std::vector<uint64_t> sorted;
    {
        std::lock_guard<std::mutex> lk(g_depHashMutex);
        sorted.assign(g_depIfaceHashes.begin(), g_depIfaceHashes.end());
    }
    std::sort(sorted.begin(), sorted.end());
    uint64_t h = 14695981039346656037ULL;
    for (uint64_t x : sorted) h = (h ^ x) * 1099511628211ULL;
    return h;
}

bool qmodLoadAndMerge(const std::string& mainPath, Ast& ast, uint32_t* root, QmodError* err) {
    Loader ld;
    ld.mainPath = mainPath;
    ld.err = err;
    const uint32_t mainRoot = *root;
    if (mainRoot >= ast.nodeCount() || ast.nodeAt(mainRoot).f[0].tag != Slot::Tag::List)
        return ld.fail("主 AST 根节点非法");

    // 1) 扫描主 AST 的顶层 require，递归加载全部 .qmod（依赖先入表）
    std::vector<Slot> mainList = ast.listAt(ast.nodeAt(mainRoot).f[0].idx);
    std::vector<std::pair<std::string, int>> mainReqs;
    for (const Slot& st : mainList) {
        if (st.tag != Slot::Tag::Node) continue;
        const Node& n = ast.nodeAt(st.idx);
        if (n.kind != NodeKind::RequireStatement || n.f[0].tag != Slot::Tag::Str) continue;
        const std::string raw = ast.strAt(n.f[0].idx);
        int di = -1;
        for (const auto& pr : mainReqs)
            if (pr.first == raw) di = pr.second;
        if (di < 0) {
            di = ld.loadRec(raw, mainPath);
            if (di < 0) return false;
            mainReqs.emplace_back(raw, di);
        }
    }

    // 2) 全局 mangle 表：所有模块导出 stem##sym -> __qm_<id>_sym
    std::unordered_map<std::string, std::string> globalMangle;
    for (const ModRec& rec : ld.mods) {
        for (const std::string& e : rec.exports)
            globalMangle[rec.stemName + "##" + e] = mangleSymbol(rec.module_id, e);
    }
    auto applyGlobalMangle = [&](Ast& a) {
        const uint32_t nstr = (uint32_t)a.stringCount();
        std::unordered_map<uint32_t, uint32_t> idmap;
        for (uint32_t i = 0; i < nstr; ++i) {
            const std::string& s = a.strAt(i);
            auto git = globalMangle.find(s);
            idmap[i] = (git == globalMangle.end()) ? i : a.intern(git->second);
        }
        remapStringSlots(a, idmap);
        rewriteStaticCalls(a, globalMangle);
    };
    for (ModRec& rec : ld.mods) {
        applyGlobalMangle(rec.ast);
        std::unordered_map<std::string, std::string> selfRename;
        for (const std::string& e : rec.exports)
            selfRename[e] = mangleSymbol(rec.module_id, e);
        renameModuleExportsScopeAware(rec.ast, rec.root, selfRename);
    }
    applyGlobalMangle(ast);

    // 3) 按 require 位置深度优先展开：依赖语句先于引用它的模块语句，保持源序
    std::vector<Slot> out;
    std::vector<uint8_t> emitted(ld.mods.size(), 0);
    std::function<bool(int)> emitRec = [&](int idx) -> bool {
        if (emitted[static_cast<size_t>(idx)]) return true;
        emitted[static_cast<size_t>(idx)] = 1;
        const ModRec& rec = ld.mods[static_cast<size_t>(idx)];
        PoolOffsets off = mergeAst(ast, rec.ast);
        const Node& rr = rec.ast.nodeAt(rec.root);
        if (rr.f[0].tag != Slot::Tag::List) return true;
        for (const Slot& s : rec.ast.listAt(rr.f[0].idx)) {
            if (s.tag == Slot::Tag::Node) {
                const Node& sn = rec.ast.nodeAt(s.idx);
                if (sn.kind == NodeKind::RequireStatement && sn.f[0].tag == Slot::Tag::Str) {
                    const std::string raw = rec.ast.strAt(sn.f[0].idx);
                    int dep = -1;
                    for (const auto& pr : rec.reqs)
                        if (pr.first == raw) {
                            dep = pr.second;
                            break;
                        }
                    if (dep < 0) {
                        const std::string abs = absolutePath(qmodResolvePath(raw, rec.abs));
                        auto pi = ld.pathIndex.find(abs);
                        if (pi != ld.pathIndex.end()) dep = pi->second;
                    }
                    if (dep >= 0 && !emitRec(dep)) return false;
                    continue;
                }
            }
            Slot ms = s;
            if (ms.tag == Slot::Tag::Node) ms.idx += off.nodes;
            else if (ms.tag == Slot::Tag::List) ms.idx += off.lists;
            else if (ms.tag == Slot::Tag::Str) ms.idx += off.strings;
            out.push_back(ms);
        }
        return true;
    };
    for (const Slot& st : mainList) {
        if (st.tag == Slot::Tag::Node) {
            const Node& sn = ast.nodeAt(st.idx);
            if (sn.kind == NodeKind::RequireStatement && sn.f[0].tag == Slot::Tag::Str) {
                const std::string raw = ast.strAt(sn.f[0].idx);
                for (const auto& pr : mainReqs)
                    if (pr.first == raw) {
                        if (!emitRec(pr.second)) return false;
                        break;
                    }
                continue;
            }
        }
        out.push_back(st);
    }
    ast.set(mainRoot, 0, Slot::ofList(ast.list(std::move(out))));
    return true;
}

}  // namespace qotc
