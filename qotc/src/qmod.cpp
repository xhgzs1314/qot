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
#include <iterator>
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
constexpr uint32_t kCompilerFingerprint = 0x514F544Du ^ 0x20261225u;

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

struct Loader {
    std::string mainPath;
    std::unordered_map<std::string, std::string> globalMangle;  // "stem##sym" -> mangled
    std::vector<std::string> stack;
    std::vector<uint64_t> depChain;
    QmodError* err = nullptr;

    bool fail(const std::string& msg) {
        if (err) err->message = msg;
        return false;
    }

    bool loadModule(const std::string& rawName, const std::string& currentFile,
                    QmodData* outData, Ast* outAst, uint32_t* outRoot) {
        const std::string resolved = qmodResolvePath(rawName, currentFile);
        if (resolved.empty()) return fail("require 目标不存在: " + rawName + "（来自 " + currentFile + "）");
        const std::string abs = absolutePath(resolved);
        for (const std::string& s : stack) {
            if (s == abs) return fail("循环依赖: " + abs);
        }
        const std::string srcText = readFile(abs);
        if (srcText.empty()) return fail("require 目标为空或不可读: " + abs);
        const uint64_t srcHash = qmodHashBytes(srcText.data(), srcText.size());
        const uint64_t moduleId = qmodHashString(abs);

        // 先解析该模块源码以获取其 require 依赖（仅内存，不落盘文本拼接）。
        SourceFile sf;
        if (!sf.load(abs, nullptr)) return fail("无法读取模块: " + abs);
        Ast raw;
        Parser parser(sf, &raw);
        uint32_t rawRoot = 0;
        try {
            rawRoot = parser.parseProgram();
        } catch (const std::exception& e) {
            return fail("模块解析失败 " + abs + ": " + e.what());
        }
        if (rawRoot >= raw.nodeCount() || raw.nodeAt(rawRoot).f[0].tag != Slot::Tag::List)
            return fail("模块 AST 格式错误: " + abs);

        stack.push_back(abs);
        std::vector<uint64_t> savedDepChain = depChain;
        std::vector<uint64_t> depHashes;
        bool ok = true;
        for (const Slot& st : raw.listAt(raw.nodeAt(rawRoot).f[0].idx)) {
            if (st.tag != Slot::Tag::Node) continue;
            const Node& n = raw.nodeAt(st.idx);
            if (n.kind == NodeKind::RequireStatement && n.f[0].tag == Slot::Tag::Str) {
                const std::string req = raw.strAt(n.f[0].idx);
                QmodData depData;
                Ast depAst;
                uint32_t depRoot = 0;
                if (!loadModule(req, abs, &depData, &depAst, &depRoot)) {
                    ok = false; break;
                }
                depHashes.push_back(depData.interface_hash);
                depChain.push_back(depData.interface_hash);
            }
        }
        stack.pop_back();
        depChain = savedDepChain;
        if (!ok) return false;

        // 两级哈希缓存：模块级键 = 源码哈希 + 依赖接口哈希 + 编译器指纹 + flags
        const std::string key = qmodModuleKey(hex64(srcHash), depHashes, kCompilerFingerprint);
        const std::string cachePath = qmodCacheRoot() + "/qmod/" + key + ".qmod";

        QmodData data;
        if (!qmodRead(cachePath, &data, nullptr) ||
            data.source_hash != srcHash || data.format_ver != kFormatVer ||
            data.compiler_fingerprint != kCompilerFingerprint ||
            data.dep_hashes != depHashes) {
            // 缓存未命中：从本次解析的 AST 构建 .qmod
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
            if (!qmodWrite(cachePath, data, &we))
                return fail("写入 .qmod 缓存失败: " + we.message);
        }

        // 登记导出名 mangle 映射（供主文件与其它模块改写 mod##sym）
        const std::string modStem = stem(abs);
        for (const auto& e : data.exports) {
            const std::string mangled = mangleSymbol(data.module_id, e);
            data.mangled_syms.push_back(mangled);
            globalMangle[modStem + "##" + e] = mangled;
        }
        if (!qmodDeserializeAst(data.ast_bytes, *outAst, outRoot, err)) return false;
        // 模块自身 AST 的导出定义改名为 mangle 名（模块内部引用同步生效）
        std::unordered_map<uint32_t, uint32_t> idmap;
        const size_t nstr = outAst->stringCount();
        std::unordered_map<std::string, std::string> selfRename;
        for (const auto& e : data.exports)
            selfRename[e] = mangleSymbol(data.module_id, e);
        for (size_t i = 0; i < nstr; ++i) {
            const std::string& s = outAst->strAt((uint32_t)i);
            std::string repl = s;
            auto git = globalMangle.find(s);
            if (git != globalMangle.end()) repl = git->second;
            else {
                auto sit = selfRename.find(s);
                if (sit != selfRename.end()) repl = sit->second;
            }
            idmap[(uint32_t)i] = (repl == s) ? (uint32_t)i : outAst->intern(repl);
        }
        (void)modStem;
        remapStringSlots(*outAst, idmap);
        *outData = data;
        return true;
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

bool qmodLoadAndMerge(const std::string& mainPath, Ast& ast, uint32_t* root, QmodError* err) {
    Loader ld;
    ld.mainPath = mainPath;
    ld.err = err;
    const uint32_t mainRoot = *root;
    if (mainRoot >= ast.nodeCount() || ast.nodeAt(mainRoot).f[0].tag != Slot::Tag::List)
        return ld.fail("主 AST 根节点非法");

    // 1) 先扫描主 AST 的全部 require 并加载为 .qmod，收集全局 mangle 映射
    struct ReqEntry { std::string name; uint32_t idx; };
    std::vector<ReqEntry> reqs;
    for (const Slot& st : ast.listAt(ast.nodeAt(mainRoot).f[0].idx)) {
        if (st.tag != Slot::Tag::Node) continue;
        const Node& n = ast.nodeAt(st.idx);
        if (n.kind == NodeKind::RequireStatement && n.f[0].tag == Slot::Tag::Str)
            reqs.push_back({ast.strAt(n.f[0].idx), st.idx});
    }
    struct Loaded {
        Ast ast;
        uint32_t root = 0;
        std::vector<std::string> topStmts;  // 槽位（节点 id 属 loaded.ast）
    };
    std::vector<Loaded> loaded;
    for (const auto& rq : reqs) {
        QmodData data;
        Loaded ldMod;
        uint32_t depRoot = 0;
        if (!ld.loadModule(rq.name, mainPath, &data, &ldMod.ast, &depRoot))
            return false;
        ldMod.root = depRoot;
        loaded.push_back(std::move(ldMod));
    }

    // 2) 主 AST 所有字符串槽按 globalMangle 改写（mod##sym -> __qm_...）
    {
        const size_t nstr = ast.stringCount();
        std::unordered_map<uint32_t, uint32_t> idmap;
        for (size_t i = 0; i < nstr; ++i) {
            auto it = ld.globalMangle.find(ast.strAt((uint32_t)i));
            idmap[(uint32_t)i] = (it == ld.globalMangle.end())
                                     ? (uint32_t)i : ast.intern(it->second);
        }
        remapStringSlots(ast, idmap);
        rewriteStaticCalls(ast, ld.globalMangle);
        if (std::getenv("QOT_QMOD_DEBUG")) {
            for (uint32_t ni = 0; ni < (uint32_t)ast.nodeCount(); ++ni) {
                const Node& n = ast.nodeAt(ni);
                if (n.kind == NodeKind::StaticMethodCall)
                    std::fprintf(stderr, "[qmod] static call f0tag=%d f1tag=%d\n",
                                 (int)n.f[0].tag, (int)n.f[1].tag);
            }
        }
    }

    // 3) 合并各 .qmod 的顶层语句到主 Start（分别带自己的字符串 mangle 偏移）
    std::vector<Slot> merged;
    for (const Slot& st : ast.listAt(ast.nodeAt(mainRoot).f[0].idx)) {
        if (st.tag == Slot::Tag::Node && ast.nodeAt(st.idx).kind == NodeKind::RequireStatement)
            continue;
        merged.push_back(st);
    }
    for (auto& lm : loaded) {
        // 模块 AST 内字符串槽先用 globalMangle 重映射
        std::unordered_map<uint32_t, uint32_t> idmap;
        for (uint32_t i = 0; i < (uint32_t)lm.ast.stringCount(); ++i) {
            auto it = ld.globalMangle.find(lm.ast.strAt(i));
            idmap[i] = (it == ld.globalMangle.end()) ? i : lm.ast.intern(it->second);
        }
        remapStringSlots(lm.ast, idmap);
        rewriteStaticCalls(lm.ast, ld.globalMangle);
        PoolOffsets off = mergeAst(ast, lm.ast);
        const Node& mroot = lm.ast.nodeAt(lm.root);
        if (mroot.f[0].tag == Slot::Tag::List) {
            for (const Slot& s : lm.ast.listAt(mroot.f[0].idx)) {
                Slot ms = s;
                if (ms.tag == Slot::Tag::Node) ms.idx += off.nodes;
                merged.push_back(ms);
            }
        }
    }
    const uint32_t newList = ast.list(std::move(merged));
    ast.set(mainRoot, 0, Slot::ofList(newList));
    if (std::getenv("QOT_QMOD_DEBUG")) {
        for (const Slot& st : ast.listAt(newList)) {
            if (st.tag != Slot::Tag::Node) continue;
            const Node& n = ast.nodeAt(st.idx);
            std::fprintf(stderr, "[qmod] kind=%s", kindName(n.kind));
            for (int k = 0; k < 2 && k < (int)n.nfields; ++k)
                if (n.f[k].tag == Slot::Tag::Str)
                    std::fprintf(stderr, " f%d='%s'", k, ast.strAt(n.f[k].idx).c_str());
            std::fprintf(stderr, "\n");
        }
    }
    return true;
}

}  // namespace qotc
