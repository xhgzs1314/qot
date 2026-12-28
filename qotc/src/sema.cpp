#include "qotc/sema.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>

#include "qotc/builtins.h"
#include "qotc/parser.h"

#ifdef _WIN32
#include <direct.h>
#define qot_getcwd _getcwd
#else
#include <unistd.h>
#define qot_getcwd getcwd
#endif

namespace qotc {

namespace {

std::string joinPath(const std::string& dir, const std::string& rel) {
    if (dir.empty()) return rel;
    const char last = dir.back();
    if (last == '/' || last == '\\') return dir + rel;
    return dir + "/" + rel;
}

bool isAbsPath(const std::string& p) {
    if (p.size() >= 2 && std::isalpha((unsigned char)p[0]) && p[1] == ':') return true;
    return !p.empty() && (p[0] == '/' || p[0] == '\\');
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

bool endsWith(const std::string& s, const char* suf) {
    const size_t n = std::strlen(suf);
    return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

// Python int(str) 的可解析性（numbercangetmaybe 的语义）。
bool pyIntParseable(const std::string& s) {
    size_t i = 0;
    const size_t n = s.size();
    while (i < n && std::isspace((unsigned char)s[i])) i++;
    if (i < n && (s[i] == '+' || s[i] == '-')) i++;
    if (i >= n) return false;
    const size_t digits = i;
    while (i < n && std::isdigit((unsigned char)s[i])) i++;
    if (i == digits) return false;
    while (i < n && std::isspace((unsigned char)s[i])) i++;
    return i == n;
}

std::string listRepr(const std::vector<std::string>& v) {
    std::string s = "[";
    for (size_t i = 0; i < v.size(); i++) {
        if (i) s += ", ";
        s += "'" + v[i] + "'";
    }
    s += "]";
    return s;
}

bool contains(const std::vector<std::string>& v, const std::string& x) {
    for (const std::string& s : v) {
        if (s == x) return true;
    }
    return false;
}

// ---------------------------------------------------------------- 常量数值
// 常量字面量的数值视图（含一元负号 / 括号）：报告 §2「字面量定型」与
// §3「常量直接做范围检查」都靠它。
struct LitNum {
    bool isNum = false;   // 是个数值常量
    bool isInt = false;   // 整数值（整数字面量，或取值为整数的浮点字面量）
    long double v = 0;
};

LitNum literalNumeric(Ast* ast, uint32_t id) {
    LitNum out;
    const Node& n = ast->nodeAt(id);
    if (n.kind == NodeKind::Literal) {
        const Slot& v = n.f[0];
        if (v.tag == Slot::Tag::Int) {
            out.isNum = true;
            out.isInt = true;
            out.v = (long double)v.ival;
            return out;
        }
        if (v.tag == Slot::Tag::BigInt) {
            const std::string text = ast->strAt(v.idx);
            out.isNum = true;
            out.v = std::strtold(text.c_str(), nullptr);
            // 大整数文本没有小数点/指数 → 视为整数值（可能超 u64，范围检查会报）。
            out.isInt = text.find_first_of(".eE") == std::string::npos;
            return out;
        }
        if (v.tag == Slot::Tag::Float) {
            out.isNum = true;
            out.v = (long double)v.fval;
            out.isInt = (std::floor(v.fval) == v.fval);
            return out;
        }
        return out;
    }
    if (n.kind == NodeKind::Parenthesized) {
        return n.f[0].tag == Slot::Tag::Node ? literalNumeric(ast, n.f[0].idx) : out;
    }
    if (n.kind == NodeKind::UnaryOp && ast->strAt(n.f[0].idx) == "UMINUS" &&
        n.f[1].tag == Slot::Tag::Node) {
        LitNum inner = literalNumeric(ast, n.f[1].idx);
        if (inner.isNum) inner.v = -inner.v;
        return inner;
    }
    return out;
}

// 数值文本（诊断用；不带多余尾零）。
std::string litText(long double v) {
    char buf[64];
    if (v == std::floor(v) && v > -9.3e18L && v < 9.3e18L) {
        std::snprintf(buf, sizeof(buf), "%lld", (long long)v);
        return buf;
    }
    std::snprintf(buf, sizeof(buf), "%.15Lg", v);
    return buf;
}

}  // namespace

Sema::Sema(Ast* ast, const std::string& baseDir, const std::string& sourceFile)
    : ast_(ast), baseDir_(baseDir), sourceFile_(sourceFile) {
    for (const auto& kv : builtinTypeHints()) {
        VarInfo vi;
        vi.kind = "builtin_function";
        vi.readonly = true;
        vi.type = "function";
        vars_[kv.first] = std::move(vi);
    }
}

std::optional<double> staticallyNumericValue(Ast* ast, uint32_t id);

void Sema::collectTopLevelFuncs(uint32_t root) {
    // 【S2 · 前向声明】顶层函数签名两遍制第一遍（主程序与模块单元同律）。
    // 旧实现只在 moduleUnit 时预登记；主程序继承"先定义后使用"，与 AOT
    // 的符号绑定 / 解释器的名字表不一致，且 require 内联后的合并单元里
    // 顶层 var 会被"函数未定义/变量未定义"误报。现在单位内所有顶层函数
    // 的名字与签名先行可见 —— 这是名字可见性，不是代码重排（顶层 var
    // 的初始化顺序仍按书写顺序）。
    const char* legacy = std::getenv("QOT_FWD_DECL");
    if (legacy != nullptr && std::strcmp(legacy, "0") == 0) return;
    const Node& n = ast_->nodeAt(root);
    if (n.kind != NodeKind::Start || n.f[0].tag != Slot::Tag::List) return;
    for (const Slot& s : ast_->listAt(n.f[0].idx)) {
        if (s.tag != Slot::Tag::Node) continue;
        const Node& st = ast_->nodeAt(s.idx);
        if (st.kind == NodeKind::TypedFuncDeclaration) {
            const std::string name = ast_->strAt(st.f[1].idx);
            if (vars_.count(name)) continue;
            VarInfo vi;
            vi.kind = "function";
            vi.type = "function";
            vi.nativeReturn = nativeTypeFromKeyword(ast_->strAt(st.f[0].idx));
            vi.returnType = nativeTypeKeyword(vi.nativeReturn);
            vi.predecl = true;
            if (st.f[3].tag == Slot::Tag::List) {
                for (const Slot& ps : ast_->listAt(st.f[3].idx)) {
                    if (ps.tag == Slot::Tag::Str) vi.params.push_back(ast_->strAt(ps.idx));
                }
            }
            if (st.f[2].tag == Slot::Tag::List) {
                for (const Slot& ts : ast_->listAt(st.f[2].idx)) {
                    if (ts.tag == Slot::Tag::Str) {
                        vi.nativeParams.push_back(nativeTypeFromKeyword(ast_->strAt(ts.idx)));
                    }
                }
            }
            vars_[name] = std::move(vi);
            continue;
        }
        if (st.kind != NodeKind::FuncDeclaration) continue;
        const std::string name = ast_->strAt(st.f[1].idx);
        auto existing = vars_.find(name);
        if (existing != vars_.end()) {
            // 已预登记（同名二次声明）或被内置/其它名字占用：
            // 交给声明点的既有判据报"已重复定义"。
            continue;
        }
        std::string rt = st.f[0].tag == Slot::Tag::Str
                             ? ast_->strAt(st.f[0].idx)
                             : "any";
        if (endsWith(rt, "_t")) rt.resize(rt.size() - 2);
        VarInfo vi;
        vi.kind = "function";
        vi.type = "function";
        vi.returnType = rt;
        vi.predecl = true;
        if (st.f[2].tag == Slot::Tag::List) {
            for (const Slot& ps : ast_->listAt(st.f[2].idx)) {
                if (ps.tag == Slot::Tag::Str) vi.params.push_back(ast_->strAt(ps.idx));
            }
        }
        vars_[name] = std::move(vi);
        // 【F-PARAMS】语法糖签名（影子字段 f[4]/f[5]；只有带糖函数才有）。
        if (st.f[4].tag != Slot::Tag::Null) {
            ParamSugar ps;
            ps.restIdx = st.f[4].tag == Slot::Tag::Int ? (int)st.f[4].ival : -1;
            ps.required = st.f[5].tag == Slot::Tag::Int ? (int)st.f[5].ival : 0;
            funcSugar_[name] = ps;
        }
    }
}

bool Sema::analyze(uint32_t root, bool moduleUnit) {
    (void)moduleUnit;   // 两遍制对主程序/模块单元同律（保留签名以兼容调用面）
    collectTopLevelFuncs(root);
    visit(root);
    return errors_.empty();
}

void Sema::setScoped(const std::string& name, VarInfo info) {
    auto it = vars_.find(name);
    UndoEntry e;
    e.name = name;
    if (it == vars_.end()) {
        e.had = false;
    } else {
        e.had = true;
        e.old = it->second;
    }
    undo_.push_back(std::move(e));
    vars_[name] = std::move(info);
}

void Sema::endScope(size_t mark) {
    while (undo_.size() > mark) {
        UndoEntry& e = undo_.back();
        if (e.had) {
            vars_[e.name] = std::move(e.old);
        } else {
            vars_.erase(e.name);
        }
        undo_.pop_back();
    }
}

void Sema::error(const std::string& msg, uint32_t nodeId) {
    // rule::nowarning 只抑制警告；error/fatal 绝不可被吞（最终设计 §9/§11）。
    const uint32_t line = ast_->nodeAt(nodeId).line;
    if (line > 0) {
        errors_.push_back("语义错误: 行 " + std::to_string(line) + " - " + msg);
    } else {
        errors_.push_back("语义错误: " + msg);
    }
}

void Sema::warn(const std::string& msg, uint32_t nodeId) {
    if (!warningEnabled_) return;
    const uint32_t line = ast_->nodeAt(nodeId).line;
    if (line > 0)
        std::fprintf(stderr, "[警告] 行 %u - %s\n", line, msg.c_str());
    else
        std::fprintf(stderr, "[警告] %s\n", msg.c_str());
}

void Sema::visitList(uint32_t listId) {
    for (const Slot& s : ast_->listAt(listId)) {
        if (s.tag == Slot::Tag::Node) visit(s.idx);
    }
}

bool Sema::numberCanGetMaybe(uint32_t nodeId) {
    const Node& n = ast_->nodeAt(nodeId);
    if (n.nfields == 0) return false;
    const Slot& f = n.f[0];
    switch (f.tag) {
        case Slot::Tag::Int:
        case Slot::Tag::BigInt:
        case Slot::Tag::Float:
        case Slot::Tag::Bool:
            return true;
        case Slot::Tag::Str:
            return pyIntParseable(ast_->strAt(f.idx));
        default:
            return false;
    }
}

std::string Sema::visit(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    switch (n.kind) {
        case NodeKind::Start:
            visitList(n.f[0].idx);
            return std::string();
        case NodeKind::VarDeclaration: return visitVarDeclaration(id);
        case NodeKind::TypedVarDeclaration: return visitTypedVarDeclaration(id);
        case NodeKind::ConstDeclaration: return visitConstDeclaration(id);
        case NodeKind::Assignment: return visitAssignment(id);
        case NodeKind::BinaryOp: return visitBinaryOp(id);
        case NodeKind::Literal: return visitLiteral(id);
        case NodeKind::Identifier: return visitIdentifier(id);
        case NodeKind::Parenthesized:
            return n.f[0].tag == Slot::Tag::Node ? visit(n.f[0].idx) : std::string();
        case NodeKind::Array: return visitArray(id);
        case NodeKind::FunctionCall: return visitFunctionCall(id);
        case NodeKind::FunctionCallStatement:
            return n.f[0].tag == Slot::Tag::Node ? visitFunctionCall(n.f[0].idx)
                                                 : std::string();
        case NodeKind::ArrayDeclaration: return visitArrayDeclaration(id);
        case NodeKind::UnaryOp: return visitUnaryOp(id);
        case NodeKind::IfStatement: return visitIfStatement(id);
        case NodeKind::EifClause: return visitEifClause(id);
        case NodeKind::ElseClause: return visitElseClause(id);
        case NodeKind::ArrayIndex: return visitArrayIndex(id);
        case NodeKind::ArrayIndexChain:
            // Python 没有独立分派（落到 return None）。
            return std::string();
        case NodeKind::WhileStatement: return visitWhileStatement(id);
        case NodeKind::FuncDeclaration: return visitFuncDeclaration(id);
        case NodeKind::TypedFuncDeclaration: return visitTypedFuncDeclaration(id);
        case NodeKind::ForStatement: return visitForStatement(id);
        case NodeKind::MethodCall: return visitMethodCall(id);
        case NodeKind::MethodCallStatement:
            return n.f[0].tag == Slot::Tag::Node ? visitMethodCall(n.f[0].idx)
                                                 : std::string();
        case NodeKind::RequireStatement: return visitRequireStatement(id);
        case NodeKind::Dict: return visitDict(id);
        case NodeKind::DictDeclaration: return visitDictDeclaration(id);
        case NodeKind::DictEntry:
            visit(n.f[0].idx);
            visit(n.f[1].idx);
            return std::string();
        case NodeKind::FunctionRef: return visitFunctionRef(id);
        case NodeKind::TryStatement:
        case NodeKind::TryFinallyStatement: return visitTryStatement(id);
        case NodeKind::ThrowStatement: return visitThrowStatement(id);
        case NodeKind::LambdaExpr: return visitLambdaExpr(id);
        case NodeKind::TernaryExpr: return visitTernaryExpr(id);
        case NodeKind::ClassDeclaration: return visitClassDeclaration(id);
        case NodeKind::MacroDeclaration: return visitMacroDeclaration(id);
        case NodeKind::MacroCall: return visitMacroCall(id);
        case NodeKind::MacroCallStatement:
            // 复刻 Python 分派表的既有缺口：SemanticAnalyzer.visit 没有
            // macro_call_statement 分支（语句位未定义宏由宏展开器兜底报
            // [4000]，不在 sema 报）。
            return std::string();
        case NodeKind::FieldAccess: return visitFieldAccess(id);
        case NodeKind::FieldAssignment: return visitFieldAssignment(id);
        case NodeKind::ReturnStatement: return visitReturnStatement(id);
        case NodeKind::Annotation: return visitAnnotation(id);
        case NodeKind::StaticMethodCall: return visitStaticMethodCall(id);
        case NodeKind::StaticMethodCallStatement:
            return n.f[0].tag == Slot::Tag::Node ? visitStaticMethodCall(n.f[0].idx)
                                                 : std::string();
        case NodeKind::ArrayAssignment:
            // 复刻 Python 分派表的缺口：没有 array_assignment 分支 →
            // 整条语句（含右值）不做静态检查。
            return std::string();
        case NodeKind::StopStatement:
        case NodeKind::ContinueStatement:
            return std::string();
        default:
            return std::string();
    }
}

std::string Sema::visitLiteral(uint32_t id) {
    const Slot& v = ast_->nodeAt(id).f[0];
    switch (v.tag) {
        case Slot::Tag::Bool: return "boolean";
        case Slot::Tag::Int:
        case Slot::Tag::BigInt:
        case Slot::Tag::Float: return "number";
        case Slot::Tag::Str: return "string";
        case Slot::Tag::Null: return "null";
        case Slot::Tag::List: return "array";
        default: return "unknown";
    }
}

std::string Sema::visitIdentifier(uint32_t id) {
    const std::string name = ast_->strAt(ast_->nodeAt(id).f[0].idx);
    auto it = vars_.find(name);
    if (it == vars_.end()) {
        error("变量 '" + name + "' 未定义，请检查是否拼写错误或未声明", id);
        return "unknown";
    }
    return it->second.type;
}

std::string Sema::visitVarDeclaration(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string name = ast_->strAt(n.f[0].idx);
    const std::string type =
        n.f[1].tag == Slot::Tag::Node ? visit(n.f[1].idx) : std::string();
    VarInfo vi;
    vi.kind = "var";
    vi.type = type.empty() ? "any" : type;
    vars_[name] = std::move(vi);
    return type;
}

namespace {

// 双操作数原生态合一：同型取同型；一侧可安全隐式扩宽到另一侧则取宽者。
// （README 表：i32→i64 / u32→u64 / u32→i64 / f32→f64 之外一律 None。）
NativeType commonNative(NativeType a, NativeType b) {
    if (a == NativeType::None || b == NativeType::None) return NativeType::None;
    if (a == b) return (isNativeInteger(a) || isNativeFloat(a)) ? a : NativeType::None;
    if (nativeImplicitOk(a, b)) return b;
    if (nativeImplicitOk(b, a)) return a;
    return NativeType::None;
}

}  // namespace

// 【可鉴符】表达式在目标类型提示下的原生态。hint 只用于给「数字字面量」定型
// （报告 §2 的第 2 条修法）：`i32 m; i32 r = m + 1;` 里的 1 按 i32 定型，
// 因此 `m + 1` 整条被证明为 i32，之后 cgen 的 nativeArith 才可能原生化。
// 返回 None 表示「静态证不出」——调用方退回旧粗粒度判据，不新增诊断。
NativeType Sema::nativeExprType(uint32_t exprId, NativeType hint, std::string* err) {
    // 注意：节点 id 0 是合法节点（首节点），不能用 0 表示「无表达式」。
    const Node& n = ast_->nodeAt(exprId);
    switch (n.kind) {
        case NodeKind::Parenthesized:
            return n.f[0].tag == Slot::Tag::Node
                       ? nativeExprType(n.f[0].idx, hint, err)
                       : NativeType::None;
        case NodeKind::UnaryOp: {
            const std::string op = ast_->strAt(n.f[0].idx);
            if (op != "UMINUS") return NativeType::None;
            return n.f[1].tag == Slot::Tag::Node
                       ? nativeExprType(n.f[1].idx, hint, err)
                       : NativeType::None;
        }
        case NodeKind::Literal: {
            const Slot& v = n.f[0];
            if (v.tag != Slot::Tag::Int && v.tag != Slot::Tag::BigInt &&
                v.tag != Slot::Tag::Float) {
                return NativeType::None;
            }
            const LitNum lit = literalNumeric(ast_, exprId);
            if (!lit.isNum) return NativeType::None;
            const NativeType target = hint;
            if (isNativeInteger(target)) {
                if (!lit.isInt) {
                    if (err != nullptr) {
                        *err = "常量 " + litText(lit.v) + " 不是整数，可鉴符 '" +
                               nativeTypeKeyword(target) + "' 必须显式转换（" +
                               nativeToFnName(target) + "(...)）";
                    }
                    return NativeType::None;
                }
                long double lo = 0, hi = 0;
                if (nativeIntRange(target, &lo, &hi) && (lit.v < lo || lit.v > hi)) {
                    if (err != nullptr) {
                        *err = "常量 " + litText(lit.v) + " 超出 " +
                               nativeTypeKeyword(target) + " 范围";
                    }
                    return NativeType::None;
                }
                return target;
            }
            if (isNativeFloat(target)) {
                if (lit.isInt) {
                    const long double bound = nativeFloatExactIntBound(target);
                    if (bound > 0 && (lit.v < -bound || lit.v > bound)) {
                        if (err != nullptr) {
                            *err = "常量 " + litText(lit.v) + " 超出 " +
                                   nativeTypeKeyword(target) + " 可精确表示的整数范围";
                        }
                        return NativeType::None;
                    }
                }
                return target;
            }
            return NativeType::None;   // 无提示：字面量本身不定原生态
        }
        case NodeKind::Identifier: {
            const std::string name = ast_->strAt(n.f[0].idx);
            auto it = vars_.find(name);
            if (it == vars_.end()) return NativeType::None;
            const VarInfo& vi = it->second;
            if (vi.kind == "function" || vi.kind == "module" ||
                vi.kind == "builtin_function" || vi.kind == "class") {
                return NativeType::None;
            }
            if (vi.nativeType != NativeType::None) return vi.nativeType;
            if (isNativeTypeKeyword(vi.type)) return nativeTypeFromKeyword(vi.type);
            return NativeType::None;
        }
        case NodeKind::BinaryOp: {
            const std::string op = ast_->strAt(n.f[0].idx);
            if (n.f[1].tag != Slot::Tag::Node || n.f[2].tag != Slot::Tag::Node) {
                return NativeType::None;
            }
            const NativeType l = nativeExprType(n.f[1].idx, hint, err);
            if (err != nullptr && !err->empty()) return NativeType::None;
            const NativeType r = nativeExprType(n.f[2].idx, hint, err);
            if (err != nullptr && !err->empty()) return NativeType::None;
            // `/` 按 QOT 语义仍是 f64（README「静态原生域语义」）；整数除法
            // 必须写 int_div，所以这里不给整数目标定型。
            if (op == "/") {
                if (isNativeFloat(l) || isNativeFloat(r)) return commonNative(l, r);
                return NativeType::None;
            }
            if (op != "+" && op != "-" && op != "*" && op != "&" && op != "|" &&
                op != "^^" && op != "<<" && op != ">>") {
                return NativeType::None;   // % ^ 与比较/逻辑：交回动态域
            }
            return commonNative(l, r);
        }
        case NodeKind::FunctionCall: {
            const std::string fname = ast_->strAt(n.f[0].idx);
            auto it = vars_.find(fname);
            if (it == vars_.end() || it->second.kind != "function") return NativeType::None;
            return it->second.nativeReturn;
        }
        default:
            return NativeType::None;
    }
}

// 【可鉴符】数值目标的核心判据：宽度 + 符号 + 常量范围。
// 返回空串 = 通过；否则为原因（由调用点加语境前缀）。
std::string Sema::typedConvProblem(NativeType target, const std::string& srcCoarse,
                                   uint32_t exprId) {
    if (!isNativeInteger(target) && !isNativeFloat(target)) return std::string();
    const std::string tkw = nativeTypeKeyword(target);
    const char* tofn = nativeToFnName(target);
    // 动态值（any）保持旧口径：运行时拆箱，静态不做宽度证明。
    if (srcCoarse == "any" || srcCoarse.empty()) return std::string();
    if (srcCoarse != "number") {
        return "类型为 " + srcCoarse + "，不能隐式转换为 " + tkw +
               "，必须显式转换（" + tofn + "(...)）";
    }
    std::string err;
    const NativeType src = nativeExprType(exprId, target, &err);
    if (!err.empty()) return err;
    if (src == NativeType::None) return std::string();   // 静态证不出：旧口径放行
    if (nativeImplicitOk(src, target)) return std::string();
    return "类型为 " + std::string(nativeTypeKeyword(src)) + "，不能隐式转换为 " + tkw +
           "，必须显式转换（" + tofn + "(...)）";
}

std::string Sema::visitTypedVarDeclaration(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string typeName = ast_->strAt(n.f[0].idx);
    const std::string name = ast_->strAt(n.f[1].idx);
    const NativeType nt = nativeTypeFromKeyword(typeName);
    // 注意：节点 id 可以是 0（首节点），不能拿 0 当「没有初值」的哨兵。
    const bool hasValue = n.f[2].tag == Slot::Tag::Node;
    const uint32_t valueId = hasValue ? n.f[2].idx : 0;
    const std::string valueType = hasValue ? visit(valueId) : std::string("null");
    if (isNativeStatic(nt) && valueType != "any" && valueType != "null" &&
        valueType != "unknown") {
        // typed 函数返回/形参的类型串就是原生关键字（如 "i64"），与粗粒度
        // "number"/"boolean" 同视为同族，避免 typed -> typed 误报。
        const NativeType vt = nativeTypeFromKeyword(valueType);
        const std::string vcoarse = isNativeInteger(vt) || isNativeFloat(vt)
                                        ? "number"
                                    : vt == NativeType::Bool ? "boolean"
                                    : vt == NativeType::Str ? "string"
                                    : vt == NativeType::Arr ? "array"
                                    : vt == NativeType::Dict ? "dict"
                                                             : valueType;
        bool ok = false;
        std::string core;   // 数值面：宽度/符号/常量范围判据（空 = 通过）
        if (isNativeInteger(nt) || isNativeFloat(nt)) {
            core = typedConvProblem(nt, vcoarse, valueId);
            ok = core.empty();
        } else {
            if (nt == NativeType::Bool) ok = (vcoarse == "boolean");
            if (nt == NativeType::Str) ok = (vcoarse == "string");
            if (nt == NativeType::Arr) ok = (vcoarse == "array" || vcoarse == "array_known");
            if (nt == NativeType::Dict) ok = (vcoarse == "dict" || vcoarse == "object");
            if (nt == NativeType::Ptr) ok = (vcoarse == "null");
        }
        if (!ok) {
            if (core.empty()) {
                error("可鉴符 '" + typeName + "' 变量 '" + name +
                          "' 的初值类型为 " + valueType + "，必须显式转换",
                      id);
            } else {
                error("可鉴符 '" + typeName + "' 变量 '" + name + "' 的初值" + core, id);
            }
            fatal_ = true;
        }
    }
    VarInfo vi;
    vi.kind = "var";
    vi.nativeType = nt;
    vi.type = typeName;
    vars_[name] = std::move(vi);
    return typeName;
}

std::string Sema::visitConstDeclaration(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string name = ast_->strAt(n.f[0].idx);
    const std::string type =
        n.f[1].tag == Slot::Tag::Node ? visit(n.f[1].idx) : std::string();
    if (vars_.count(name)) {
        error("常量 '" + name + "' 已重复定义", id);
        return type;
    }
    VarInfo vi;
    vi.kind = "const";
    vi.readonly = true;
    vi.type = type.empty() ? "any" : type;
    vars_[name] = std::move(vi);
    return type;
}

std::string Sema::visitAssignment(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string name = ast_->strAt(n.f[0].idx);
    const bool hasValue = n.f[1].tag == Slot::Tag::Node;
    const uint32_t valueId = hasValue ? n.f[1].idx : 0;
    const std::string type = hasValue ? visit(valueId) : std::string();
    auto it = vars_.find(name);
    if (it == vars_.end()) {
        error("变量 '" + name + "' 未定义", id);
        return type;
    }
    if (it->second.readonly) {
        error("不能修改常量 '" + name + "' 的值", id);
    }
    // 【可鉴符】typed 赋值同样走宽度等级表（报告 §3「别只修一处」）：
    // i32 = i64 / i64 = f64 这类退化必须在编译期挡住。
    const NativeType nt = it->second.nativeType;
    if (isNativeStatic(nt) && !type.empty() && type != "any" && type != "null" &&
        type != "unknown") {
        const NativeType vt = nativeTypeFromKeyword(type);
        const std::string coarse = isNativeInteger(vt) || isNativeFloat(vt) ? "number"
                                  : vt == NativeType::Bool ? "boolean"
                                  : vt == NativeType::Str ? "string"
                                  : vt == NativeType::Arr ? "array"
                                  : vt == NativeType::Dict ? "dict"
                                                           : type;
        const std::string core = typedConvProblem(nt, coarse, valueId);
        if (!core.empty()) {
            error("可鉴符 '" + std::string(nativeTypeKeyword(nt)) + "' 变量 '" + name +
                      "' 的赋值" + core,
                  id);
            fatal_ = true;
        }
    }
    // typed 变量的类型恒为声明类型（旧实现会被 RHS 粗粒度串覆盖）。
    if (nt == NativeType::None) it->second.type = type.empty() ? "any" : type;
    return type;
}

std::string Sema::visitBinaryOp(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string op = ast_->strAt(n.f[0].idx);
    const uint32_t leftId = n.f[1].idx;
    const uint32_t rightId = n.f[2].idx;
    const std::string leftType =
        n.f[1].tag == Slot::Tag::Node ? visit(leftId) : std::string();
    const std::string rightType =
        n.f[2].tag == Slot::Tag::Node ? visit(rightId) : std::string();
    auto coarse = [](const std::string& t) -> std::string {
        NativeType nt = nativeTypeFromKeyword(t);
        if (isNativeInteger(nt) || isNativeFloat(nt)) return "number";
        if (nt == NativeType::Bool) return "boolean";
        if (nt == NativeType::Str) return "string";
        return t;
    };
    const std::string ltype = coarse(leftType), rtype = coarse(rightType);

    if (op == ">" || op == "<" || op == ">=" || op == "<=" || op == "==" || op == "!=") {
        if (ltype != "number" && !numberCanGetMaybe(leftId)) {
            if (ltype != "any") {
                if (ltype != "boolean" && ltype != "string" && ltype != "null") {
                    if (ltype != "object") {
                        error("比较运算符 '" + op + "' 左边的操作数必须是数字类型，实际是 " +
                                  ltype,
                              id);
                    }
                }
            }
        }
        if (rtype != "number" && !numberCanGetMaybe(rightId)) {
            if (rtype != "any") {
                if (rtype != "boolean" && rtype != "string" && rtype != "null") {
                    if (rtype != "object") {
                        error("比较运算符 '" + op + "' 右边的操作数必须是数字类型，实际是 " +
                                  rtype,
                              id);
                    }
                }
            }
        }
        return "boolean";
    }
    if (op == "+" || op == "-" || op == "*" || op == "/" || op == "%") {
        if (ltype != "number" && !numberCanGetMaybe(leftId)) {
            if (ltype != "array_known" && ltype != "string") {
                if (!ltype.empty() && ltype != "any") {
                    if (ltype != "object") {
                        error("运算符 '" + op + "' 左边的操作数必须是数字类型，实际是 " +
                                  ltype,
                              id);
                    }
                }
            }
        }
        if (rtype != "number" && !numberCanGetMaybe(rightId)) {
            if (rtype != "array_known" && rtype != "string") {
                if (!rtype.empty() && rtype != "any") {
                    if (rtype != "object") {
                        error("运算符 '" + op + "' 右边的操作数必须是数字类型，实际是 " +
                                  rtype,
                              id);
                    }
                }
            }
        }
        return "number";
    }
    return leftType;
}

std::string Sema::visitArray(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    if (n.f[0].tag != Slot::Tag::List) return "array";
    for (const Slot& e : ast_->listAt(n.f[0].idx)) {
        if (e.tag == Slot::Tag::Node) visit(e.idx);
    }
    return "array";
}

std::string Sema::visitArrayDeclaration(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string name = ast_->strAt(n.f[0].idx);
    const Slot elements = n.f[1];
    const uint32_t line = n.line;
    // 复刻 visit_var_declaration(('var_declaration', name, ('array', elements, line), line))
    const uint32_t arrId = ast_->add(NodeKind::Array, line);
    ast_->set(arrId, 0, elements);
    const uint32_t varId = ast_->add(NodeKind::VarDeclaration, line);
    ast_->set(varId, 0, Slot::ofStr(ast_->intern(name)));
    ast_->set(varId, 1, Slot::ofNode(arrId));
    visitVarDeclaration(varId);
    return "array";
}

std::string Sema::visitDict(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    if (n.f[0].tag == Slot::Tag::List) {
        for (const Slot& e : ast_->listAt(n.f[0].idx)) {
            if (e.tag != Slot::Tag::Node) continue;
            const Node& entry = ast_->nodeAt(e.idx);
            if (entry.nfields >= 2) {
                if (entry.f[0].tag == Slot::Tag::Node) visit(entry.f[0].idx);
                if (entry.f[1].tag == Slot::Tag::Node) visit(entry.f[1].idx);
            }
        }
    }
    return "dict";
}

std::string Sema::visitDictDeclaration(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string name = ast_->strAt(n.f[0].idx);
    const Slot entries = n.f[1];
    const uint32_t line = n.line;
    const uint32_t dictId = ast_->add(NodeKind::Dict, line);
    ast_->set(dictId, 0, entries);
    const uint32_t varId = ast_->add(NodeKind::VarDeclaration, line);
    ast_->set(varId, 0, Slot::ofStr(ast_->intern(name)));
    ast_->set(varId, 1, Slot::ofNode(dictId));
    visitVarDeclaration(varId);
    return "dict";
}

std::string Sema::visitFunctionCall(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string funcName = ast_->strAt(n.f[0].idx);
    std::vector<uint32_t> args;
    if (n.f[1].tag == Slot::Tag::List) {
        for (const Slot& a : ast_->listAt(n.f[1].idx)) {
            if (a.tag == Slot::Tag::Node) args.push_back(a.idx);
        }
    }

    if (!vars_.count(funcName) && !requireif_) {
        error("函数 '" + funcName + "' 未定义", id);
        return "any";
    }

    const auto& hints = builtinTypeHints();
    auto hintIt = hints.find(funcName);
    if (hintIt != hints.end()) {
        const BuiltinHint& h = hintIt->second;
        if (h.argc != -1 && (int)args.size() != h.argc) {
            error("函数 '" + funcName + "' 需要 " + std::to_string(h.argc) +
                      " 个参数，但传入了 " + std::to_string(args.size()) + " 个",
                  id);
            fatal_ = true;
        }
        for (size_t i = 0; i < args.size(); i++) {
            const std::string argType = visit(args[i]);
            if (!contains(h.args, "any") && !contains(h.args, argType)) {
                error("函数 '" + funcName + "' 的第 " + std::to_string(i + 1) +
                          " 个参数类型错误：预期 " + listRepr(h.args) + "，但得到 " +
                          argType,
                      id);
            }
        }
        return h.ret;
    }

    auto it = vars_.find(funcName);
    if (it == vars_.end()) return "any";
    if (it->second.kind == "class") {
        auto clsIt = classes_.find(funcName);
        if (clsIt != classes_.end()) {
            auto initIt = clsIt->second.methods.find("init");
            if (initIt != clsIt->second.methods.end()) {
                size_t want = initIt->second.first.size();
                // 【F-PARAMS】init 带默认参数时下限放宽到 required。
                auto reqIt = methodRequired_.find(funcName + "__init");
                if (reqIt != methodRequired_.end()) {
                    const size_t req = (size_t)reqIt->second;
                    if (args.size() < req || args.size() > want) {
                        error("构造 " + funcName + "() 需要 " + std::to_string(req) +
                                  "~" + std::to_string(want) +
                                  " 个参数（init），但传入了 " +
                                  std::to_string(args.size()) + " 个",
                              id);
                        fatal_ = true;
                    }
                } else if (want != args.size()) {
                    error("构造 " + funcName + "() 需要 " + std::to_string(want) +
                              " 个参数（init），但传入了 " + std::to_string(args.size()) +
                              " 个",
                          id);
                    fatal_ = true;
                }
            }
        }
        for (uint32_t a : args) visit(a);
        return "object";
    }
    if (it->second.kind != "function") {
        for (uint32_t a : args) visit(a);
        return "any";
    }
    // 【F-PARAMS】带糖函数的 arity：required <= argc <= total（可变参无上限）。
    {
        auto sg = funcSugar_.find(funcName);
        if (sg != funcSugar_.end()) {
            const int nNamed =
                sg->second.restIdx >= 0 ? sg->second.restIdx : (int)it->second.params.size();
            const int argc = (int)args.size();
            if (argc < sg->second.required) {
                error("函数 '" + funcName + "' 至少需要 " +
                          std::to_string(sg->second.required) + " 个参数，但传入了 " +
                          std::to_string(argc) + " 个",
                      id);
                fatal_ = true;
            } else if (sg->second.restIdx < 0 && argc > nNamed) {
                error("函数 '" + funcName + "' 最多接受 " + std::to_string(nNamed) +
                          " 个参数，但传入了 " + std::to_string(argc) + " 个",
                      id);
                fatal_ = true;
            }
        }
    }
    // 【可鉴符 · typed 实参】报告 §3 B4：实参路径此前完全没有检查。
    // 只对 typed 函数生效（老函数参数不写类型，语义保持不变）。
    const std::vector<NativeType>& nparams = it->second.nativeParams;
    if (!nparams.empty()) {
        if ((int)args.size() != (int)nparams.size() && !funcSugar_.count(funcName)) {
            error("函数 '" + funcName + "' 需要 " + std::to_string(nparams.size()) +
                      " 个参数，但传入了 " + std::to_string(args.size()) + " 个",
                  id);
            fatal_ = true;
        }
        const size_t ncheck = std::min(args.size(), nparams.size());
        for (size_t i = 0; i < ncheck; i++) {
            const std::string argType = visit(args[i]);
            const NativeType want = nparams[i];
            if (!isNativeStatic(want)) continue;   // any 形参：动态逃生口
            if (argType == "any" || argType == "unknown" || argType.empty()) continue;
            const NativeType got = nativeTypeFromKeyword(argType);
            const std::string coarse = isNativeInteger(got) || isNativeFloat(got) ? "number"
                                      : got == NativeType::Bool ? "boolean"
                                      : got == NativeType::Str ? "string"
                                      : got == NativeType::Arr ? "array"
                                      : got == NativeType::Dict ? "dict"
                                                                : argType;
            const std::string core = typedConvProblem(want, coarse, args[i]);
            if (!core.empty()) {
                error("可鉴符函数 '" + funcName + "' 的第 " + std::to_string(i + 1) +
                          " 个实参" + core,
                      id);
                fatal_ = true;
            }
        }
    }
    return it->second.returnType;
}

std::string Sema::visitFunctionRef(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string name = ast_->strAt(n.f[0].idx);
    if (!vars_.count(name)) {
        error("函数引用 '" + name + "' 未定义", id);
        return "any";
    }
    return "function_ref";
}

std::string Sema::visitUnaryOp(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string op = ast_->strAt(n.f[0].idx);
    const uint32_t exprId = n.f[1].idx;
    if (op == "UMINUS") {
        const std::string exprType =
            n.f[1].tag == Slot::Tag::Node ? visit(exprId) : std::string();
        if (exprType != "number" && !numberCanGetMaybe(exprId)) {
            error("一元负号不能用于 " + exprType + " 类型", id);
        }
        return "number";
    }
    if (op == "NOT") {
        if (n.f[1].tag == Slot::Tag::Node) visit(exprId);
        return "boolean";
    }
    error("未知一元运算符: " + op, id);
    return "unknown";
}

std::string Sema::visitIfStatement(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    if (n.f[0].tag == Slot::Tag::Node) visit(n.f[0].idx);
    if (n.f[1].tag == Slot::Tag::List) visitList(n.f[1].idx);
    if (n.f[2].tag == Slot::Tag::List) visitList(n.f[2].idx);
    if (n.f[3].tag == Slot::Tag::Node) visit(n.f[3].idx);
    return std::string();
}

std::string Sema::visitEifClause(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string condType =
        n.f[0].tag == Slot::Tag::Node ? visit(n.f[0].idx) : std::string();
    if (condType != "number" && condType != "boolean") {
        error("eif条件表达式必须是布尔类型，实际是 " + condType, id);
    }
    if (n.f[1].tag == Slot::Tag::List) visitList(n.f[1].idx);
    return std::string();
}

std::string Sema::visitElseClause(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    if (n.f[0].tag == Slot::Tag::List) visitList(n.f[0].idx);
    return std::string();
}

std::string Sema::visitWhileStatement(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string condType =
        n.f[0].tag == Slot::Tag::Node ? visit(n.f[0].idx) : std::string();
    if (condType != "number" && condType != "boolean") {
        error("while条件表达式必须是布尔类型，实际是 " + condType, id);
    }
    if (n.f[1].tag == Slot::Tag::List) visitList(n.f[1].idx);
    return std::string();
}

std::string Sema::visitArrayIndex(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string varName = ast_->strAt(n.f[0].idx);
    const uint32_t indexId = n.f[1].idx;
    // 复刻 self.visit(('identifier', var_name))：构造临时 identifier 节点。
    std::string varType;
    auto it = vars_.find(varName);
    if (it != vars_.end()) {
        varType = it->second.type;
    } else {
        varType = "unknown";
        error("变量 '" + varName + "' 未定义，请检查是否拼写错误或未声明", id);
    }
    if (varType == "dict") {
        const std::string indexType =
            n.f[1].tag == Slot::Tag::Node ? visit(indexId) : std::string();
        if (indexType != "string" && indexType != "any") {
            error("字典键必须是字符串类型，实际是 " + indexType, id);
        }
        return "any";
    }
    if (varType == "array") {
        const std::string indexType =
            n.f[1].tag == Slot::Tag::Node ? visit(indexId) : std::string();
        if (indexType != "number" && indexType != "any") {
            error("数组索引必须是数字类型，实际是 " + indexType, id);
        }
        return "array_known";
    }
    if (varType == "any") return "any";
    if (varType == "string") return "string";
    return "unknown";
}

std::string Sema::visitForStatement(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string varName = ast_->strAt(n.f[0].idx);
    if (vars_.count(varName)) {
        error("循环变量 '" + varName + "' 已定义", id);
    }
    if (n.f[1].tag == Slot::Tag::Node) {
        const Node& range = ast_->nodeAt(n.f[1].idx);
        if (range.kind == NodeKind::RangeExpr) {
            const std::string startType =
                range.f[0].tag == Slot::Tag::Node ? visit(range.f[0].idx) : std::string();
            const std::string endType =
                range.f[1].tag == Slot::Tag::Node ? visit(range.f[1].idx) : std::string();
            if (range.f[2].tag == Slot::Tag::Node) {
                checkForStep(range.f[2].idx, id, false);
                visit(range.f[2].idx);
            }
            if (startType != "number" && startType != "any") {
                error("for 区间起点必须是数字，实际是 " + startType, id);
            }
            if (endType != "number" && endType != "any") {
                error("for 区间终点必须是数字，实际是 " + endType, id);
            }
        } else if (range.kind == NodeKind::SteppedExpr) {
            const std::string baseType =
                range.f[0].tag == Slot::Tag::Node ? visit(range.f[0].idx) : std::string();
            if (range.f[1].tag == Slot::Tag::Node) {
                checkForStep(range.f[1].idx, id, true);
                visit(range.f[1].idx);
            }
            if (baseType != "number" && baseType != "array" && baseType != "string" &&
                baseType != "dict" && baseType != "null" && baseType != "boolean" &&
                baseType != "any" && baseType != "object") {
                error("for 循环的 range 必须是数字/数组/字符串/字典，实际是 " + baseType,
                      id);
            }
        } else {
            const std::string rangeType = visit(n.f[1].idx);
            if (rangeType != "number" && rangeType != "array" && rangeType != "string" &&
                rangeType != "dict" && rangeType != "null" && rangeType != "boolean" &&
                rangeType != "any" && rangeType != "object") {
                error("for循环的range必须是数字/数组/字符串/字典，实际是 " + rangeType,
                      id);
            }
        }
    }
    const size_t mark = beginScope();
    VarInfo loopVar;
    loopVar.kind = "loop_var";
    loopVar.type = "any";
    setScoped(varName, std::move(loopVar));
    if (n.f[2].tag == Slot::Tag::List) visitList(n.f[2].idx);
    endScope(mark);
    return std::string();
}

void Sema::checkForStep(uint32_t stepId, uint32_t nodeId, bool seqForm) {
    const auto v = staticallyNumericValue(ast_, stepId);
    if (!v) {
        error("for 的 by 步长必须是编译期数字字面量（动态步长请用 loop 循环自行控制）",
              nodeId);
        fatal_ = true;
        return;
    }
    if (*v == 0) {
        error("for 的 by 步长不能为 0（半开区间下 by 0 是死循环/空转 bug）", nodeId);
        fatal_ = true;
        return;
    }
    if (seqForm && std::floor(*v) != *v) {
        error("序列迭代的 by 步长必须是整数（下标跳步）；小数步长仅区间形态允许",
              nodeId);
        fatal_ = true;
    }
}

std::string Sema::visitFuncDeclaration(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    std::string returnType = ast_->strAt(n.f[0].idx);
    const std::string funcName = ast_->strAt(n.f[1].idx);
    // 【S2】命中预登记条目 = 这就是签名表里第一次声明的落点 → 不算重复；
    // 若条目已被 var/其它函数覆盖（predecl 已为 false）→ 照旧报重复。
    auto preIt = vars_.find(funcName);
    if (preIt != vars_.end() && preIt->second.predecl) {
        preIt->second.predecl = false;
    } else if (preIt != vars_.end()) {
        error("函数 '" + funcName + "' 已重复定义", id);
    }
    if (endsWith(returnType, "_t")) returnType.resize(returnType.size() - 2);

    VarInfo vi;
    vi.kind = "function";
    vi.type = "function";
    vi.returnType = returnType;
    if (n.f[2].tag == Slot::Tag::List) {
        for (const Slot& ps : ast_->listAt(n.f[2].idx)) {
            if (ps.tag == Slot::Tag::Str) vi.params.push_back(ast_->strAt(ps.idx));
        }
    }
    vars_[funcName] = std::move(vi);  // 函数名保留（体内递归可见）
    // 【F-PARAMS】语法糖签名登记（声明点，与预扫同源）。
    if (n.f[4].tag != Slot::Tag::Null) {
        ParamSugar ps;
        ps.restIdx = n.f[4].tag == Slot::Tag::Int ? (int)n.f[4].ival : -1;
        ps.required = n.f[5].tag == Slot::Tag::Int ? (int)n.f[5].ival : 0;
        funcSugar_[funcName] = ps;
    }

    const size_t mark = beginScope();
    if (n.f[2].tag == Slot::Tag::List) {
        for (const Slot& ps : ast_->listAt(n.f[2].idx)) {
            if (ps.tag != Slot::Tag::Str) continue;
            VarInfo p;
            p.kind = "param";
            p.type = "any";
            setScoped(ast_->strAt(ps.idx), std::move(p));
        }
    }
    fnDepth_++;
    m4Stack_.emplace_back(std::string(), std::string());
    if (n.f[3].tag == Slot::Tag::List) visitList(n.f[3].idx);
    m4Stack_.pop_back();
    fnDepth_--;
    endScope(mark);
    return "function";
}

std::string Sema::visitTypedFuncDeclaration(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string funcName = ast_->strAt(n.f[1].idx);
    const NativeType ret = nativeTypeFromKeyword(ast_->strAt(n.f[0].idx));
    auto preIt = vars_.find(funcName);
    if (preIt != vars_.end() && preIt->second.predecl) {
        preIt->second.predecl = false;
    } else if (preIt != vars_.end()) {
        error("函数 '" + funcName + "' 已重复定义", id);
    }
    VarInfo vi;
    vi.kind = "function";
    vi.type = "function";
    vi.nativeReturn = ret;
    vi.returnType = nativeTypeKeyword(ret);
    if (n.f[3].tag == Slot::Tag::List) {
        for (const Slot& ps : ast_->listAt(n.f[3].idx)) {
            if (ps.tag == Slot::Tag::Str) vi.params.push_back(ast_->strAt(ps.idx));
        }
    }
    if (n.f[2].tag == Slot::Tag::List) {
        for (const Slot& ts : ast_->listAt(n.f[2].idx)) {
            if (ts.tag == Slot::Tag::Str) {
                vi.nativeParams.push_back(nativeTypeFromKeyword(ast_->strAt(ts.idx)));
            }
        }
    }
    const std::vector<NativeType> paramTypes = vi.nativeParams;
    vars_[funcName] = std::move(vi);

    const size_t mark = beginScope();
    if (n.f[3].tag == Slot::Tag::List) {
        size_t k = 0;
        for (const Slot& ps : ast_->listAt(n.f[3].idx)) {
            if (ps.tag != Slot::Tag::Str) continue;
            VarInfo p;
            p.kind = "param";
            p.type = k < paramTypes.size() ? nativeTypeKeyword(paramTypes[k]) : "any";
            p.nativeType = k < paramTypes.size() ? paramTypes[k] : NativeType::None;
            setScoped(ast_->strAt(ps.idx), std::move(p));
            k++;
        }
    }
    const NativeType prevReturn = currentReturnNative_;
    currentReturnNative_ = ret;
    fnDepth_++;
    m4Stack_.emplace_back(std::string(), std::string());
    if (n.f[5].tag == Slot::Tag::List) visitList(n.f[5].idx);
    m4Stack_.pop_back();
    fnDepth_--;
    currentReturnNative_ = prevReturn;
    endScope(mark);
    return "function";
}

std::string Sema::visitMethodCall(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    if (n.f[0].tag == Slot::Tag::Node) visit(n.f[0].idx);
    if (n.f[2].tag == Slot::Tag::List) {
        for (const Slot& a : ast_->listAt(n.f[2].idx)) {
            if (a.tag == Slot::Tag::Node) visit(a.idx);
        }
    }
    return "any";
}

void Sema::checkModuleMember(const Slot& left, const std::string& member, const Slot& args,
                             uint32_t nodeId) {
    if (left.tag != Slot::Tag::Node) return;
    const Node& ln = ast_->nodeAt(left.idx);
    if (ln.kind != NodeKind::Identifier) return;
    const std::string modName = ast_->strAt(ln.f[0].idx);
    auto it = vars_.find(modName);
    if (it == vars_.end() || it->second.kind != "module") return;
    auto funcsIt = moduleFuncs_.find(modName);
    if (funcsIt == moduleFuncs_.end() || funcsIt->second.empty()) return;
    auto fn = funcsIt->second.find(member);
    if (fn == funcsIt->second.end()) {
        error("模块 '" + modName + "' 没有成员 '" + member + "'", nodeId);
        return;
    }
    int nArgs = 0;
    if (args.tag == Slot::Tag::List) nArgs = (int)ast_->listAt(args.idx).size();
    if (fn->second != nArgs) {
        error("模块函数 '" + modName + "##" + member + "' 需要 " +
                  std::to_string(fn->second) + " 个参数，但传入了 " +
                  std::to_string(nArgs) + " 个",
              nodeId);
    }
}

std::string Sema::visitStaticMethodCall(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string methodName = ast_->strAt(n.f[1].idx);
    const std::string leftType =
        n.f[0].tag == Slot::Tag::Node ? visit(n.f[0].idx) : std::string();
    if (leftType != "dict" && leftType != "module" && leftType != "any") {
        error("左值不是模块或字典，无法调用成员 '" + methodName + "'", id);
    }
    checkModuleMember(n.f[0], methodName, n.f[2], id);
    if (n.f[2].tag == Slot::Tag::List) {
        for (const Slot& a : ast_->listAt(n.f[2].idx)) {
            if (a.tag == Slot::Tag::Node) visit(a.idx);
        }
    }
    return "any";
}

std::string Sema::visitRequireStatement(uint32_t id) {
    const std::string libName = ast_->strAt(ast_->nodeAt(id).f[0].idx);
    const std::string moduleName = stem(baseName(libName));
    registerModuleUnit(moduleName, libName);
    VarInfo vi;
    vi.kind = "module";
    vi.readonly = true;
    vi.type = "module";
    vars_[moduleName] = std::move(vi);
    requireif_ = false;
    return "module";
}

std::string Sema::resolveModulePath(const std::string& libName) const {
    if (isAbsPath(libName)) return libName;
    const std::string base = baseDir_.empty() ? "." : baseDir_;
    return joinPath(base, libName);
}

void Sema::registerModuleUnit(const std::string& moduleName, const std::string& libName) {
    if (moduleFuncs_.count(moduleName) || moduleLoading_.count(moduleName)) return;
    if (!endsWith(libName, ".qot")) {
        moduleFuncs_[moduleName] = {};
        return;
    }
    // 复刻 Python 的既有缺口：_register_module_unit 用
    // `isinstance(mast, list)` 判断解析结果，而 QotPlyParser.parse 返回的是
    // `('start', [...], 0)` 元组 —— 永远 False。因此模块函数面恒为空、
    // require 不递归解析（`mod##fn` 的成员检查退化为放行）。
    // 设置 QOT_SEMA_MODULE_CHECK=1 可启用真实登记（行为比 Python 严格，
    // 会报 Python 不报的模块成员错误；默认关闭以保证逐位一致）。
    if (std::getenv("QOT_SEMA_MODULE_CHECK") == nullptr) {
        moduleFuncs_[moduleName] = {};
        return;
    }
    const std::string path = resolveModulePath(libName);
    std::FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) {
        moduleFuncs_[moduleName] = {};
        return;
    }
    std::fclose(fp);

    moduleLoading_.insert(moduleName);
    try {
        SourceFile src;
        Diag err;
        if (!src.load(path, &err)) {
            moduleFuncs_[moduleName] = {};
            moduleLoading_.erase(moduleName);
            return;
        }
        Ast tmp;
        Parser parser(src, &tmp);
        // 模块语法错误：Python 侧是 SystemExit（不被 except Exception 捕获）→
        // 整个编译失败。这里同样让 CompileError 传播。
        const uint32_t root = parser.parseProgram();
        std::unordered_map<std::string, int> funcs;
        std::vector<std::string> reqs;
        // 【M-MOD】显式导出清单（与 Inliner::parseExportList 逐字同规则）：
        //   有清单 → 模块面 = 清单 ∩ 本单元顶层函数；清单里若出现未声明符号
        //            → 编译期致命（拼错导出名是典型的静默坑）。
        std::vector<std::string> exportList;
        bool hasExport = false;
        std::unordered_set<std::string> declaredTop;
        const Node& rn = tmp.nodeAt(root);
        if (rn.f[0].tag == Slot::Tag::List) {
            for (const Slot& s : tmp.listAt(rn.f[0].idx)) {
                if (s.tag != Slot::Tag::Node) continue;
                const Node& st = tmp.nodeAt(s.idx);
                if (st.kind == NodeKind::FuncDeclaration) {
                    int argc = 0;
                    if (st.f[2].tag == Slot::Tag::List) {
                        argc = (int)tmp.listAt(st.f[2].idx).size();
                    }
                    funcs[tmp.strAt(st.f[1].idx)] = argc;
                    declaredTop.insert(tmp.strAt(st.f[1].idx));
                } else if (st.kind == NodeKind::RequireStatement) {
                    reqs.push_back(tmp.strAt(st.f[0].idx));
                } else if (st.kind == NodeKind::VarDeclaration ||
                           st.kind == NodeKind::ConstDeclaration ||
                           st.kind == NodeKind::ArrayDeclaration ||
                           st.kind == NodeKind::DictDeclaration) {
                    if (st.f[0].tag == Slot::Tag::Str) {
                        declaredTop.insert(tmp.strAt(st.f[0].idx));
                    }
                } else if (st.kind == NodeKind::Annotation &&
                           st.f[0].tag == Slot::Tag::Str) {
                    const std::string text = tmp.strAt(st.f[0].idx);
                    if (text.rfind("export", 0) == 0) {
                        size_t p = 6;
                        while (p < text.size() &&
                               std::isspace((unsigned char)text[p])) {
                            p++;
                        }
                        if (p < text.size() && text[p] == ':') {
                            hasExport = true;
                            p++;
                            std::string nm;
                            for (; p <= text.size(); p++) {
                                const bool sep = p == text.size() || text[p] == ',' ||
                                                 text[p] == ';' ||
                                                 std::isspace((unsigned char)text[p]);
                                if (sep) {
                                    if (!nm.empty()) exportList.push_back(nm);
                                    nm.clear();
                                } else {
                                    nm.push_back(text[p]);
                                }
                            }
                        }
                    }
                }
            }
        }
        if (hasExport) {
            std::unordered_set<std::string> keep;
            for (const std::string& nm : exportList) {
                if (!declaredTop.count(nm)) {
                    errors_.push_back("语义错误: 模块 '" + moduleName +
                                      "' 的导出清单含有未声明的符号 '" + nm + "'");
                    fatal_ = true;
                }
                keep.insert(nm);
            }
            std::unordered_map<std::string, int> filtered;
            for (const auto& kv : funcs) {
                if (keep.count(kv.first)) filtered[kv.first] = kv.second;
            }
            funcs.swap(filtered);
        }
        moduleFuncs_[moduleName] = funcs;
        const std::string savedBase = baseDir_;
        baseDir_ = dirName(absolutePath(path));
        for (const std::string& dep : reqs) {
            registerModuleUnit(stem(baseName(dep)), dep);
        }
        baseDir_ = savedBase;
    } catch (const CompileError&) {
        moduleLoading_.erase(moduleName);
        throw;
    } catch (...) {
        moduleFuncs_[moduleName] = {};
    }
    moduleLoading_.erase(moduleName);
}

std::string Sema::visitTryStatement(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    if (n.f[0].tag == Slot::Tag::List) visitList(n.f[0].idx);
    if (n.f[2].tag == Slot::Tag::List) {
        const size_t mark = beginScope();
        if (n.f[1].tag == Slot::Tag::Str) {
            VarInfo vi;
            vi.kind = "var";
            vi.type = "any";
            setScoped(ast_->strAt(n.f[1].idx), std::move(vi));
        }
        visitList(n.f[2].idx);
        endScope(mark);
    }
    // 【F-FINALLY】第 4 字段 = finally 体（独立 kind，与既有 3 字段 try
    // 完全并存；这里只多查一段，catch 面与 try_statement 同律）。
    if (n.kind == NodeKind::TryFinallyStatement && n.f[3].tag == Slot::Tag::List) {
        visitList(n.f[3].idx);
    }
    return std::string();
}

std::string Sema::visitThrowStatement(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    if (n.f[0].tag == Slot::Tag::Node) visit(n.f[0].idx);
    return std::string();
}

std::string Sema::visitLambdaExpr(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const size_t mark = beginScope();
    if (n.f[0].tag == Slot::Tag::List) {
        for (const Slot& ps : ast_->listAt(n.f[0].idx)) {
            if (ps.tag != Slot::Tag::Str) continue;
            VarInfo vi;
            vi.kind = "param";
            vi.type = "any";
            setScoped(ast_->strAt(ps.idx), std::move(vi));
        }
    }
    fnDepth_++;
    m4Stack_.emplace_back(std::string(), std::string());
    std::string result;
    if (n.f[1].tag == Slot::Tag::Node) result = visit(n.f[1].idx);
    m4Stack_.pop_back();
    fnDepth_--;
    endScope(mark);
    return result.empty() ? "function" : result;
}

std::string Sema::visitTernaryExpr(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    if (n.f[0].tag == Slot::Tag::Node) visit(n.f[0].idx);
    const std::string tType =
        n.f[1].tag == Slot::Tag::Node ? visit(n.f[1].idx) : std::string();
    const std::string eType =
        n.f[2].tag == Slot::Tag::Node ? visit(n.f[2].idx) : std::string();
    if (tType == eType && !tType.empty() && tType != "unknown") return tType;
    return "any";
}

void Sema::checkMethodBody(const std::string& cname, const std::string& mname,
                           const std::vector<std::string>& params, uint32_t bodyListId,
                           uint32_t /*nodeId*/) {
    const size_t mark = beginScope();
    VarInfo self;
    self.kind = "param";
    self.type = "object";
    setScoped("this", std::move(self));
    for (const std::string& p : params) {
        VarInfo vi;
        vi.kind = "param";
        vi.type = "any";
        setScoped(p, std::move(vi));
    }
    m4Stack_.emplace_back(cname, mname);
    visitList(bodyListId);
    m4Stack_.pop_back();
    endScope(mark);
}

std::string Sema::visitClassDeclaration(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string cname = ast_->strAt(n.f[0].idx);
    if (fnDepth_ > 0) {
        error("class 声明仅限顶层（当前在函数体内）：'" + cname + "'", id);
        fatal_ = true;
        return std::string();
    }
    if (vars_.count(cname) || classes_.count(cname)) {
        error("类 '" + cname + "' 已定义（类名与函数/变量共享命名面）", id);
        fatal_ = true;
        return std::string();
    }
    ClassInfo info;
    if (n.f[1].tag != Slot::Tag::List) {
        classes_[cname] = info;
        return "object";
    }
    const std::vector<Slot>& members = ast_->listAt(n.f[1].idx);
    for (const Slot& ms : members) {
        if (ms.tag != Slot::Tag::Node) continue;
        const Node& m = ast_->nodeAt(ms.idx);
        if (m.kind == NodeKind::Field) {
            const std::string fname = ast_->strAt(m.f[0].idx);
            if (contains(info.fields, fname)) {
                error("类 '" + cname + "' 的字段 '" + fname + "' 重复声明", id);
                fatal_ = true;
                continue;
            }
            info.fields.push_back(fname);
            if (m.f[1].tag == Slot::Tag::Node) visit(m.f[1].idx);
        } else if (m.kind == NodeKind::Method) {
            const std::string mname = ast_->strAt(m.f[1].idx);
            if (info.methods.count(mname) || contains(info.fields, mname)) {
                error("类 '" + cname + "' 的成员 '" + mname + "' 重复声明", id);
                fatal_ = true;
                continue;
            }
            std::vector<std::string> params;
            if (m.f[2].tag == Slot::Tag::List) {
                for (const Slot& ps : ast_->listAt(m.f[2].idx)) {
                    if (ps.tag == Slot::Tag::Str) params.push_back(ast_->strAt(ps.idx));
                }
            }
            uint32_t bodyList = m.f[3].tag == Slot::Tag::List ? m.f[3].idx : UINT32_MAX;
            info.methods[mname] = std::make_pair(params, bodyList);
            // 【F-PARAMS】方法带默认参数 → 记必填下限（init 的构造调用点用）。
            if (m.f[4].tag != Slot::Tag::Null && m.f[5].tag == Slot::Tag::Int) {
                methodRequired_[cname + "__" + mname] = (int)m.f[5].ival;
            }
        }
    }
    classes_[cname] = std::move(info);
    VarInfo vi;
    vi.kind = "class";
    vi.readonly = true;
    vi.type = "object";
    vars_[cname] = std::move(vi);

    // 方法体检查（this 为隐式首参；init 禁 return）
    for (const Slot& ms : members) {
        if (ms.tag != Slot::Tag::Node) continue;
        const Node& m = ast_->nodeAt(ms.idx);
        if (m.kind != NodeKind::Method) continue;
        const std::string mname = ast_->strAt(m.f[1].idx);
        auto it = classes_[cname].methods.find(mname);
        if (it == classes_[cname].methods.end()) continue;
        if (it->second.second == UINT32_MAX) continue;
        checkMethodBody(cname, mname, it->second.first, it->second.second, id);
    }
    return "object";
}

std::string Sema::visitMacroDeclaration(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string mname = ast_->strAt(n.f[0].idx);
    if (fnDepth_ > 0) {
        error("macro 声明仅限顶层（当前在函数体内）：'" + mname + "'", id);
        fatal_ = true;
        return std::string();
    }
    if (macroNames_.count(mname)) {
        error("宏 '" + mname + "' 已定义（宏名不可重复定义）", id);
        fatal_ = true;
        return std::string();
    }
    std::vector<std::string> params;
    if (n.f[1].tag == Slot::Tag::List) {
        for (const Slot& ps : ast_->listAt(n.f[1].idx)) {
            if (ps.tag == Slot::Tag::Str) params.push_back(ast_->strAt(ps.idx));
        }
    }
    macroNames_[mname] = (int)params.size();

    const size_t mark = beginScope();
    for (const std::string& p : params) {
        VarInfo vi;
        vi.kind = "param";
        vi.type = "any";
        setScoped(p, std::move(vi));
    }
    if (n.f[2].tag == Slot::Tag::List) visitList(n.f[2].idx);
    endScope(mark);
    return "any";
}

std::string Sema::visitMacroCall(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    const std::string mname = ast_->strAt(n.f[0].idx);
    macroNames_.emplace("swap", 2);
    macroNames_.emplace("unless", 2);
    if (!macroNames_.count(mname)) {
        error("宏 '" + mname + "' 未定义（name!() 调用只解析编译期宏）", id);
        fatal_ = true;
        return "any";
    }
    if (n.f[1].tag == Slot::Tag::List) {
        for (const Slot& a : ast_->listAt(n.f[1].idx)) {
            if (a.tag == Slot::Tag::Node) visit(a.idx);
        }
    }
    if (n.f[2].tag == Slot::Tag::List) visitList(n.f[2].idx);
    return "any";
}

std::string Sema::visitFieldAccess(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    if (n.f[0].tag == Slot::Tag::Node) visit(n.f[0].idx);
    return "any";
}

std::string Sema::visitFieldAssignment(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    if (n.f[0].tag == Slot::Tag::Node) visit(n.f[0].idx);
    if (n.f[2].tag == Slot::Tag::Node) visit(n.f[2].idx);
    return "any";
}

std::string Sema::visitReturnStatement(uint32_t id) {
    const Node& n = ast_->nodeAt(id);
    if (!m4Stack_.empty() && m4Stack_.back().second == "init") {
        error("init（构造器）体内不能使用 return —— 构造恒返回对象本身", id);
        fatal_ = true;
        return std::string();
    }
    if (n.f[0].tag == Slot::Tag::Node) {
        const std::string rt = visit(n.f[0].idx);
        if (isNativeStatic(currentReturnNative_) && rt != "any" && rt != "unknown") {
            bool ok = false;
            NativeType rtNative = nativeTypeFromKeyword(rt);
            std::string core;   // 数值面：宽度/符号/常量范围（空 = 通过）
            if (isNativeInteger(currentReturnNative_) || isNativeFloat(currentReturnNative_)) {
                const std::string coarse =
                    isNativeInteger(rtNative) || isNativeFloat(rtNative) ? "number" : rt;
                core = typedConvProblem(currentReturnNative_, coarse, n.f[0].idx);
                ok = core.empty();
            }
            if (currentReturnNative_ == NativeType::Bool) ok = (rt == "boolean");
            if (currentReturnNative_ == NativeType::Str) ok = (rt == "string");
            if (!ok) {
                if (!core.empty()) {
                    error("可鉴符函数返回类型 " +
                              std::string(nativeTypeKeyword(currentReturnNative_)) +
                              " 与返回值" + core,
                          id);
                } else {
                    error("可鉴符函数返回类型 " +
                              std::string(nativeTypeKeyword(currentReturnNative_)) +
                              " 与返回值类型 " + rt + " 不匹配（需显式转换）",
                          id);
                }
                fatal_ = true;
            }
        }
        return rt;
    }
    return std::string();
}

std::string Sema::visitAnnotation(uint32_t id) {
    const std::string content = ast_->strAt(ast_->nodeAt(id).f[0].idx);
    if (content == "rule::nowarning") warningEnabled_ = false;  // 仅关闭警告
    return "annotation";
}

// ---------------------------------------------------------------- 常量求值
std::optional<double> staticallyNumericValue(Ast* ast, uint32_t id) {
    const Node& n = ast->nodeAt(id);
    if (n.kind == NodeKind::Literal) {
        const Slot& v = n.f[0];
        if (v.tag == Slot::Tag::Int) return (double)v.ival;
        if (v.tag == Slot::Tag::BigInt)
            return std::strtod(ast->strAt(v.idx).c_str(), nullptr);
        if (v.tag == Slot::Tag::Float) return v.fval;
        return std::nullopt;
    }
    if (n.kind == NodeKind::Parenthesized) {
        return n.f[0].tag == Slot::Tag::Node ? staticallyNumericValue(ast, n.f[0].idx)
                                             : std::nullopt;
    }
    if (n.kind == NodeKind::UnaryOp) {
        const std::string op = ast->strAt(n.f[0].idx);
        if (op != "UMINUS") return std::nullopt;
        if (n.f[1].tag != Slot::Tag::Node) return std::nullopt;
        const auto v = staticallyNumericValue(ast, n.f[1].idx);
        if (!v) return std::nullopt;
        return -*v;
    }
    if (n.kind == NodeKind::BinaryOp) {
        const std::string op = ast->strAt(n.f[0].idx);
        if (op != "+" && op != "-" && op != "*" && op != "/" && op != "%" && op != "^")
            return std::nullopt;
        if (n.f[1].tag != Slot::Tag::Node || n.f[2].tag != Slot::Tag::Node)
            return std::nullopt;
        const auto a = staticallyNumericValue(ast, n.f[1].idx);
        const auto b = staticallyNumericValue(ast, n.f[2].idx);
        if (!a || !b) return std::nullopt;
        if (op == "+") return *a + *b;
        if (op == "-") return *a - *b;
        if (op == "*") return *a * *b;
        if (op == "/") {
            if (*b == 0.0) return std::nullopt;
            return *a / *b;
        }
        if (op == "%") {
            if (*b == 0.0) return std::nullopt;
            return std::fmod(*a, *b);
        }
        return std::pow(*a, *b);
    }
    return std::nullopt;
}

}  // namespace qotc
