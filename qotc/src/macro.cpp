#include "qotc/macro.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#include "qotc/common.h"

namespace qotc {

namespace {

MValuePtr mvNull() {
    auto v = std::make_shared<MValue>();
    v->kind = MValue::Kind::Null;
    return v;
}
MValuePtr mvBool(bool b) {
    auto v = std::make_shared<MValue>();
    v->kind = MValue::Kind::Bool;
    v->b = b;
    return v;
}
MValuePtr mvInt(int64_t i) {
    auto v = std::make_shared<MValue>();
    v->kind = MValue::Kind::Int;
    v->i = i;
    return v;
}
MValuePtr mvFloat(double f) {
    auto v = std::make_shared<MValue>();
    v->kind = MValue::Kind::Float;
    v->f = f;
    return v;
}
MValuePtr mvStr(const std::string& s) {
    auto v = std::make_shared<MValue>();
    v->kind = MValue::Kind::String;
    v->s = s;
    return v;
}
MValuePtr mvArr() {
    auto v = std::make_shared<MValue>();
    v->kind = MValue::Kind::Array;
    return v;
}
MValuePtr mvDict() {
    auto v = std::make_shared<MValue>();
    v->kind = MValue::Kind::Dict;
    return v;
}

bool truthy(const MValuePtr& v) {
    switch (v->kind) {
        case MValue::Kind::Null: return false;
        case MValue::Kind::Bool: return v->b;
        case MValue::Kind::Int: return v->i != 0;
        case MValue::Kind::Float: return v->f != 0.0;
        case MValue::Kind::String: return !v->s.empty();
        case MValue::Kind::Array: return !v->arr.empty();
        case MValue::Kind::Dict: return !v->dict.empty();
    }
    return false;
}

double toNum(const MValuePtr& v) {
    switch (v->kind) {
        case MValue::Kind::Int: return (double)v->i;
        case MValue::Kind::Float: return v->f;
        case MValue::Kind::Bool: return v->b ? 1.0 : 0.0;
        case MValue::Kind::String: return std::strtod(v->s.c_str(), nullptr);
        default: return 0.0;
    }
}

int64_t toInt(const MValuePtr& v) {
    switch (v->kind) {
        case MValue::Kind::Int: return v->i;
        case MValue::Kind::Float: return (int64_t)v->f;
        case MValue::Kind::Bool: return v->b ? 1 : 0;
        case MValue::Kind::String: return (int64_t)std::strtod(v->s.c_str(), nullptr);
        default: return 0;
    }
}

std::string displayStr(const MValuePtr& v) {
    switch (v->kind) {
        case MValue::Kind::Null: return "null";
        case MValue::Kind::Bool: return v->b ? "true" : "false";
        case MValue::Kind::Int: return std::to_string(v->i);
        case MValue::Kind::Float: return pyReprDouble(v->f);
        case MValue::Kind::String: return v->s;
        case MValue::Kind::Array: return "[array]";
        case MValue::Kind::Dict: return "[dict]";
    }
    return "";
}

const MValuePtr* findKey(const MValuePtr& d, const char* key) {
    for (const auto& kv : d->dict) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

bool isNameField(const char* nm) {
    if (!nm) return false;
    return std::strcmp(nm, "name") == 0 || std::strcmp(nm, "op") == 0 ||
           std::strcmp(nm, "ret_type") == 0 || std::strcmp(nm, "var") == 0 ||
           std::strcmp(nm, "lib") == 0 || std::strcmp(nm, "text") == 0 ||
           std::strcmp(nm, "catch_var") == 0;
}

}  // namespace

MacroExpander::MacroExpander(Ast* ast, std::string filename)
    : ast_(ast), filename_(std::move(filename)) {
    const char* dl = std::getenv("QOT_MACRO_DEPTH");
    const char* sl = std::getenv("QOT_MACRO_LIMIT");
    if (dl) {
        const int v = std::atoi(dl);
        if (v > 0) depthLimit_ = v;
        else if (v == 0) depthLimit_ = 0;
    }
    if (sl) {
        const long long v = std::atoll(sl);
        if (v > 0) stepLimit_ = v;
        else if (v == 0) stepLimit_ = 0;
    }
}

void MacroExpander::tick() {
    steps_++;
    if (stepLimit_ && steps_ > stepLimit_) {
        throw CompileError(Diag{4000, Level::Error,
                                "宏展开超限（steps=" + std::to_string(steps_) +
                                    "，上限 " + std::to_string(stepLimit_) +
                                    "；可用环境变量 QOT_MACRO_LIMIT 调整，0 = 不限）",
                                filename_, 0, 0, ""});
    }
}

void MacroExpander::enter() {
    depth_++;
    if (depthLimit_ && depth_ > depthLimit_) {
        throw CompileError(Diag{4000, Level::Error,
                                "宏展开超限（depth=" + std::to_string(depth_) +
                                    "，上限 " + std::to_string(depthLimit_) +
                                    "；可用环境变量 QOT_MACRO_DEPTH 调整，0 = 不限）",
                                filename_, 0, 0, ""});
    }
}

void MacroExpander::leave() { depth_--; }

// ---------------------------------------------------------------- 值域转换
MValuePtr MacroExpander::slotToValue(const Slot& s) {
    switch (s.tag) {
        case Slot::Tag::Node: return astToValue(s.idx);
        case Slot::Tag::List: return astListToValue(s.idx);
        case Slot::Tag::Str: return mvStr(ast_->strAt(s.idx));
        case Slot::Tag::Bytes: return mvStr(ast_->strAt(s.idx));
        case Slot::Tag::Int: return mvInt(s.ival);
        case Slot::Tag::BigInt: return mvInt(std::strtoll(ast_->strAt(s.idx).c_str(), nullptr, 10));
        case Slot::Tag::Float: return mvFloat(s.fval);
        case Slot::Tag::Bool: return mvBool(s.ival != 0);
        case Slot::Tag::Null: return mvNull();
    }
    return mvNull();
}

MValuePtr MacroExpander::astListToValue(uint32_t listId) {
    auto out = mvArr();
    for (const Slot& s : ast_->listAt(listId)) out->arr.push_back(slotToValue(s));
    return out;
}

MValuePtr MacroExpander::astToValue(uint32_t nodeId) {
    const Node n = ast_->nodeAt(nodeId);
    if (n.kind == NodeKind::DictEntry) {
        // Python 的无名 tuple → 位置数组
        auto arr = mvArr();
        arr->arr.push_back(slotToValue(n.f[0]));
        arr->arr.push_back(slotToValue(n.f[1]));
        return arr;
    }
    auto d = mvDict();
    d->dict.emplace_back("kind", mvStr(kindName(n.kind)));
    const int count = kindFieldCount(n.kind);
    for (int i = 0; i < count; i++) {
        const char* nm = kindFieldName(n.kind, i);
        if (!nm) break;
        d->dict.emplace_back(nm, slotToValue(n.f[i]));
    }
    if (n.line) d->dict.emplace_back("line", mvInt(n.line));
    return d;
}

Slot MacroExpander::valueToAst(const MValuePtr& v) {
    switch (v->kind) {
        case MValue::Kind::Null:
            return Slot::null();
        case MValue::Kind::Bool:
            return Slot::ofBool(v->b);
        case MValue::Kind::Int:
            return Slot::ofInt(v->i);
        case MValue::Kind::Float:
            return Slot::ofFloat(v->f);
        case MValue::Kind::String:
            return Slot::ofStr(ast_->intern(v->s));
        case MValue::Kind::Array: {
            std::vector<Slot> items;
            for (const MValuePtr& x : v->arr) items.push_back(valueToAst(x));
            return Slot::ofList(ast_->list(std::move(items)));
        }
        case MValue::Kind::Dict: {
            const MValuePtr* k = findKey(v, "kind");
            if (!k || (*k)->kind != MValue::Kind::String) {
                throw CompileError(Diag{4000, Level::Error,
                                        "宏返回值不是 AST 节点（缺 \"kind\" 字段）",
                                        filename_, lineHint_, 0, ""});
            }
            const NodeKind kind = kindFromName((*k)->s.c_str());
            if (kind == NodeKind::KindCount) {
                throw CompileError(Diag{4000, Level::Error,
                                        "宏返回了未知节点类型 \"" + (*k)->s +
                                            "\"（不在 NODE_FIELDS 登记表）",
                                        filename_, lineHint_, 0, ""});
            }
            const int count = kindFieldCount(kind);
            const uint32_t id = ast_->add(kind, 0);
            for (int i = 0; i < count; i++) {
                const char* nm = kindFieldName(kind, i);
                const MValuePtr* fv = findKey(v, nm);
                if (!fv) {
                    throw CompileError(Diag{4000, Level::Error,
                                            "宏返回节点缺少字段 \"" + std::string(nm) +
                                                "\"（kind=" + (*k)->s + "）",
                                            filename_, lineHint_, 0, ""});
                }
                if (std::strcmp(nm, "entries") == 0 && (*fv)->kind == MValue::Kind::Array) {
                    // entries：数组的 [k, v] → DictEntry 节点
                    std::vector<Slot> entries;
                    for (const MValuePtr& e : (*fv)->arr) {
                        if (e->kind != MValue::Kind::Array || e->arr.size() < 2) {
                            throw CompileError(Diag{4000, Level::Error,
                                                    "dict entries 元素必须是 [key, value] 数组",
                                                    filename_, lineHint_, 0, ""});
                        }
                        const uint32_t eid = ast_->add(NodeKind::DictEntry, 0);
                        ast_->set(eid, 0, valueToAst(e->arr[0]));
                        ast_->set(eid, 1, valueToAst(e->arr[1]));
                        entries.push_back(Slot::ofNode(eid));
                    }
                    ast_->set(id, i, Slot::ofList(ast_->list(std::move(entries))));
                } else {
                    ast_->set(id, i, valueToAst(*fv));
                }
            }
            const MValuePtr* ln = findKey(v, "line");
            if (ln && (*ln)->kind == MValue::Kind::Int) {
                ast_->setLine(id, (uint32_t)(*ln)->i);
            }
            return Slot::ofNode(id);
        }
    }
    return Slot::null();
}

// ---------------------------------------------------------------- 最小解释器
bool MacroExpander::execBlock(uint32_t listId, Env* env, MValuePtr* ret) {
    if (listId == UINT32_MAX) return false;
    for (const Slot& s : ast_->listAt(listId)) {
        if (s.tag != Slot::Tag::Node) continue;
        if (execStmt(s.idx, env, ret)) return true;
    }
    return false;
}

bool MacroExpander::execStmt(uint32_t stmtId, Env* env, MValuePtr* ret) {
    const Node n = ast_->nodeAt(stmtId);
    switch (n.kind) {
        case NodeKind::VarDeclaration:
        case NodeKind::ConstDeclaration:
        case NodeKind::Assignment: {
            MValuePtr v = eval(n.f[1].idx, env);
            (*env)[ast_->strAt(n.f[0].idx)] = v;
            return false;
        }
        case NodeKind::ReturnStatement: {
            *ret = n.f[0].tag == Slot::Tag::Node ? eval(n.f[0].idx, env) : mvNull();
            return true;
        }
        case NodeKind::FunctionCallStatement:
            eval(n.f[0].idx, env);
            return false;
        case NodeKind::MacroCallStatement:
            expandBodyCall(n.f[0].idx, env);
            return false;
        case NodeKind::MacroCall:
            expandBodyCall(stmtId, env);
            return false;
        case NodeKind::IfStatement: {
            MValuePtr cond = eval(n.f[0].idx, env);
            if (truthy(cond)) {
                return execBlock(n.f[1].tag == Slot::Tag::List ? n.f[1].idx : UINT32_MAX,
                                 env, ret);
            }
            if (n.f[2].tag == Slot::Tag::List) {
                for (const Slot& ec : ast_->listAt(n.f[2].idx)) {
                    if (ec.tag != Slot::Tag::Node) continue;
                    const Node en = ast_->nodeAt(ec.idx);
                    MValuePtr c = eval(en.f[0].idx, env);
                    if (truthy(c)) {
                        return execBlock(
                            en.f[1].tag == Slot::Tag::List ? en.f[1].idx : UINT32_MAX, env,
                            ret);
                    }
                }
            }
            if (n.f[3].tag == Slot::Tag::Node) {
                const Node en = ast_->nodeAt(n.f[3].idx);
                if (en.kind == NodeKind::ElseClause && en.f[0].tag == Slot::Tag::List) {
                    return execBlock(en.f[0].idx, env, ret);
                }
            }
            return false;
        }
        case NodeKind::ArrayAssignment: {
            MValuePtr val = eval(n.f[1].idx, env);
            const Slot target = n.f[0];
            if (target.tag != Slot::Tag::Node) return false;
            const Node tn = ast_->nodeAt(target.idx);
            if (tn.kind == NodeKind::ArrayIndex) {
                const std::string name = ast_->strAt(tn.f[0].idx);
                auto it = env->find(name);
                if (it == env->end()) return false;
                MValuePtr idx = eval(tn.f[1].idx, env);
                if (it->second->kind == MValue::Kind::Array) {
                    const int64_t i = toInt(idx);
                    if (i >= 0 && i < (int64_t)it->second->arr.size()) {
                        it->second->arr[(size_t)i] = val;
                    }
                } else if (it->second->kind == MValue::Kind::Dict) {
                    const std::string key = displayStr(idx);
                    for (auto& kv : it->second->dict) {
                        if (kv.first == key) {
                            kv.second = val;
                            break;
                        }
                    }
                }
            }
            return false;
        }
        default:
            return false;
    }
}

MValuePtr MacroExpander::expandBodyCall(uint32_t callId, Env* env) {
    const Node call = ast_->nodeAt(callId);
    const std::string mname = ast_->strAt(call.f[0].idx);
    const uint32_t line = call.line ? call.line : lineHint_;
    std::vector<MValuePtr> args;
    if (call.f[1].tag == Slot::Tag::List) {
        for (const Slot& a : ast_->listAt(call.f[1].idx)) {
            if (a.tag == Slot::Tag::Node) args.push_back(eval(a.idx, env));
        }
    }
    if (call.f[2].tag == Slot::Tag::List) args.push_back(astListToValue(call.f[2].idx));
    auto it = macros_.find(mname);
    if (it == macros_.end()) {
        throw CompileError(Diag{4000, Level::Error, "宏 '" + mname + "' 未定义", filename_,
                                (int)line, 0, ""});
    }
    if (args.size() != it->second.params.size()) {
        throw CompileError(Diag{4000, Level::Error,
                                "宏 '" + mname + "' 需要 " +
                                    std::to_string(it->second.params.size()) +
                                    " 个参数，但传入了 " + std::to_string(args.size()) + " 个",
                                filename_, (int)line, 0, ""});
    }
    MValuePtr value = runMacro(mname, args, line);
    if (value->kind == MValue::Kind::Array) {
        throw CompileError(Diag{4000, Level::Error,
                                "宏 '" + mname + "' 返回语句块，不能用于表达式位置",
                                filename_, (int)line, 0, ""});
    }
    lineHint_ = (int)line;
    Slot node = valueToAst(value);
    if (node.tag == Slot::Tag::Node) {
        fillLines(node.idx);
        return astToValue(node.idx);
    }
    return value;
}

MValuePtr MacroExpander::callBuiltin(const std::string& name,
                                     std::vector<MValuePtr> args, uint32_t /*line*/) {
    auto arg = [&](size_t i) -> MValuePtr {
        return i < args.size() ? args[i] : mvNull();
    };
    if (name == "output") return mvNull();
    if (name == "str") return mvStr(displayStr(arg(0)));
    if (name == "int_to_str") return mvStr(std::to_string(toInt(arg(0))));
    if (name == "to_num") return mvFloat(toNum(arg(0)));
    if (name == "str_to_num") {
        // 整数形态保留：纯整数字面量 → Int，与 qotrt_str_to_num 同律。
        if (arg(0)->kind == MValue::Kind::String) {
            const std::string& s = arg(0)->s;
            size_t p = 0;
            while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' ||
                                    s[p] == '\r' || s[p] == '\v' || s[p] == '\f')) p++;
            size_t e = s.size();
            while (e > p && (s[e-1] == ' ' || s[e-1] == '\t' || s[e-1] == '\n' ||
                             s[e-1] == '\r' || s[e-1] == '\v' || s[e-1] == '\f')) e--;
            size_t q = p;
            if (q < e && (s[q] == '+' || s[q] == '-')) q++;
            bool plain = q < e;
            for (size_t k = q; k < e; k++)
                if (s[k] < '0' || s[k] > '9') { plain = false; break; }
            if (plain) {
                char* end = nullptr;
                long long iv = std::strtoll(s.substr(p, e - p).c_str(), &end, 10);
                if (end && *end == '\0') return mvInt(iv);
            }
        }
        return mvFloat(toNum(arg(0)));
    }
    if (name == "type_of") {
        switch (arg(0)->kind) {
            case MValue::Kind::Null: return mvStr("null");
            case MValue::Kind::Bool: return mvStr("boolean");
            case MValue::Kind::Int:
            case MValue::Kind::Float: return mvStr("number");
            case MValue::Kind::String: return mvStr("string");
            case MValue::Kind::Array: return mvStr("array");
            case MValue::Kind::Dict: return mvStr("dict");
        }
    }
    if (name == "arr_len" || name == "glen" || name == "str_len" || name == "len") {
        if (arg(0)->kind == MValue::Kind::Array) return mvInt((int64_t)arg(0)->arr.size());
        if (arg(0)->kind == MValue::Kind::Dict) return mvInt((int64_t)arg(0)->dict.size());
        if (arg(0)->kind == MValue::Kind::String)
            return mvInt((int64_t)arg(0)->s.size());
        return mvInt(0);
    }
    if (name == "arr_push") {
        if (arg(0)->kind == MValue::Kind::Array) arg(0)->arr.push_back(arg(1));
        return mvNull();
    }
    if (name == "dict_keys") {
        auto out = mvArr();
        if (arg(0)->kind == MValue::Kind::Dict) {
            for (const auto& kv : arg(0)->dict) out->arr.push_back(mvStr(kv.first));
        }
        return out;
    }
    if (name == "to_array") {
        if (arg(0)->kind == MValue::Kind::Array) return arg(0);
        auto out = mvArr();
        out->arr.push_back(arg(0));
        return out;
    }
    throw CompileError(Diag{4000, Level::Error,
                            "宏体内置函数 '" + name +
                                "' 在 qotc 宏展开器中未实现（P2 受限面）",
                            filename_, lineHint_, 0, ""});
}

MValuePtr MacroExpander::eval(uint32_t exprId, Env* env) {
    const Node e = ast_->nodeAt(exprId);
    switch (e.kind) {
        case NodeKind::Literal:
            return slotToValue(e.f[0]);
        case NodeKind::Identifier: {
            const std::string name = ast_->strAt(e.f[0].idx);
            auto it = env->find(name);
            if (it == env->end()) {
                throw CompileError(Diag{4000, Level::Error,
                                        "宏体执行失败：变量 '" + name + "' 未定义",
                                        filename_, lineHint_, 0, ""});
            }
            return it->second;
        }
        case NodeKind::Parenthesized:
            return eval(e.f[0].idx, env);
        case NodeKind::Array: {
            auto out = mvArr();
            if (e.f[0].tag == Slot::Tag::List) {
                for (const Slot& x : ast_->listAt(e.f[0].idx)) {
                    if (x.tag == Slot::Tag::Node) out->arr.push_back(eval(x.idx, env));
                }
            }
            return out;
        }
        case NodeKind::Dict: {
            auto out = mvDict();
            if (e.f[0].tag == Slot::Tag::List) {
                for (const Slot& es : ast_->listAt(e.f[0].idx)) {
                    if (es.tag != Slot::Tag::Node) continue;
                    const Node en = ast_->nodeAt(es.idx);
                    MValuePtr k = eval(en.f[0].idx, env);
                    MValuePtr v = eval(en.f[1].idx, env);
                    out->dict.emplace_back(displayStr(k), v);
                }
            }
            return out;
        }
        case NodeKind::ArrayIndex: {
            const std::string name = ast_->strAt(e.f[0].idx);
            auto it = env->find(name);
            if (it == env->end()) {
                throw CompileError(Diag{4000, Level::Error,
                                        "宏体执行失败：变量 '" + name + "' 未定义",
                                        filename_, lineHint_, 0, ""});
            }
            MValuePtr idx = eval(e.f[1].idx, env);
            if (it->second->kind == MValue::Kind::Dict) {
                const std::string key = displayStr(idx);
                for (const auto& kv : it->second->dict) {
                    if (kv.first == key) return kv.second;
                }
                return mvNull();
            }
            if (it->second->kind == MValue::Kind::Array) {
                const int64_t i = toInt(idx);
                if (i >= 0 && i < (int64_t)it->second->arr.size()) {
                    return it->second->arr[(size_t)i];
                }
                return mvNull();
            }
            return mvNull();
        }
        case NodeKind::ArrayIndexChain: {
            MValuePtr base = eval(e.f[0].idx, env);
            MValuePtr idx = eval(e.f[1].idx, env);
            if (base->kind == MValue::Kind::Array) {
                const int64_t i = toInt(idx);
                if (i >= 0 && i < (int64_t)base->arr.size()) return base->arr[(size_t)i];
            } else if (base->kind == MValue::Kind::Dict) {
                const std::string key = displayStr(idx);
                for (const auto& kv : base->dict) {
                    if (kv.first == key) return kv.second;
                }
            }
            return mvNull();
        }
        case NodeKind::UnaryOp: {
            const std::string op = ast_->strAt(e.f[0].idx);
            MValuePtr v = eval(e.f[1].idx, env);
            if (op == "UMINUS") {
                if (v->kind == MValue::Kind::Int) return mvInt(-v->i);
                return mvFloat(-toNum(v));
            }
            return mvBool(!truthy(v));
        }
        case NodeKind::TernaryExpr: {
            MValuePtr c = eval(e.f[0].idx, env);
            return truthy(c) ? eval(e.f[1].idx, env) : eval(e.f[2].idx, env);
        }
        case NodeKind::BinaryOp: {
            const std::string op = ast_->strAt(e.f[0].idx);
            MValuePtr a = eval(e.f[1].idx, env);
            MValuePtr b = eval(e.f[2].idx, env);
            // 【F-SUGAR】空值合并（宏是编译期纯表达式，无副作用，可先求值两侧）。
            if (op == "??") return a->kind == MValue::Kind::Null ? b : a;
            if (op == "&&") return mvBool(truthy(a) && truthy(b));
            if (op == "||") return mvBool(truthy(a) || truthy(b));
            if (op == "==") {
                if (a->kind == MValue::Kind::String || b->kind == MValue::Kind::String)
                    return mvBool(displayStr(a) == displayStr(b));
                if (a->kind == MValue::Kind::Bool || b->kind == MValue::Kind::Bool)
                    return mvBool(truthy(a) == truthy(b));
                return mvBool(toNum(a) == toNum(b));
            }
            if (op == "!=") {
                if (a->kind == MValue::Kind::String || b->kind == MValue::Kind::String)
                    return mvBool(displayStr(a) != displayStr(b));
                return mvBool(toNum(a) != toNum(b));
            }
            if (op == "+") {
                if (a->kind == MValue::Kind::String || b->kind == MValue::Kind::String) {
                    return mvStr(displayStr(a) + displayStr(b));
                }
                if (a->kind == MValue::Kind::Array && b->kind == MValue::Kind::Array) {
                    auto out = mvArr();
                    out->arr = a->arr;
                    for (const auto& x : b->arr) out->arr.push_back(x);
                    return out;
                }
                if (a->kind == MValue::Kind::Int && b->kind == MValue::Kind::Int)
                    return mvInt(a->i + b->i);
                return mvFloat(toNum(a) + toNum(b));
            }
            if (a->kind == MValue::Kind::Int && b->kind == MValue::Kind::Int &&
                (op == "-" || op == "*" || op == "%")) {
                if (op == "-") return mvInt(a->i - b->i);
                if (op == "*") return mvInt(a->i * b->i);
                if (b->i == 0) return mvInt(0);
                return mvInt(a->i % b->i);
            }
            if (a->kind == MValue::Kind::String && b->kind == MValue::Kind::String) {
                if (op == ">") return mvBool(a->s > b->s);
                if (op == "<") return mvBool(a->s < b->s);
                if (op == ">=") return mvBool(a->s >= b->s);
                if (op == "<=") return mvBool(a->s <= b->s);
            }
            if (op == ">") return mvBool(toNum(a) > toNum(b));
            if (op == "<") return mvBool(toNum(a) < toNum(b));
            if (op == ">=") return mvBool(toNum(a) >= toNum(b));
            if (op == "<=") return mvBool(toNum(a) <= toNum(b));
            if (op == "-") return mvFloat(toNum(a) - toNum(b));
            if (op == "*") return mvFloat(toNum(a) * toNum(b));
            if (op == "/") {
                if (toNum(b) == 0.0) {
                    throw CompileError(Diag{4000, Level::Error,
                                            "宏体执行失败：ZeroDivisionError",
                                            filename_, lineHint_, 0, ""});
                }
                return mvFloat(toNum(a) / toNum(b));
            }
            if (op == "%") {
                if (toNum(b) == 0.0) return mvFloat(0);
                return mvFloat(std::fmod(toNum(a), toNum(b)));
            }
            if (op == "^") return mvFloat(std::pow(toNum(a), toNum(b)));
            return mvNull();
        }
        case NodeKind::FunctionCall: {
            const std::string name = ast_->strAt(e.f[0].idx);
            std::vector<MValuePtr> args;
            if (e.f[1].tag == Slot::Tag::List) {
                for (const Slot& a : ast_->listAt(e.f[1].idx)) {
                    if (a.tag == Slot::Tag::Node) args.push_back(eval(a.idx, env));
                }
            }
            return callBuiltin(name, std::move(args), e.line);
        }
        case NodeKind::MacroCall:
            return expandBodyCall(exprId, env);
        default:
            throw CompileError(Diag{4000, Level::Error,
                                    "宏体执行失败：不支持的节点 " +
                                        std::string(kindName(e.kind)) +
                                        "（qotc 受限解释器）",
                                    filename_, lineHint_, 0, ""});
    }
}

MValuePtr MacroExpander::runMacro(const std::string& name,
                                  const std::vector<MValuePtr>& args, uint32_t line) {
    auto it = macros_.find(name);
    if (it == macros_.end()) {
        throw CompileError(Diag{4000, Level::Error, "宏 '" + name + "' 未定义", filename_,
                                (int)line, 0, ""});
    }
    const MacroDef& def = it->second;
    if (args.size() != def.params.size()) {
        throw CompileError(Diag{4000, Level::Error,
                                "宏 '" + name + "' 需要 " + std::to_string(def.params.size()) +
                                    " 个参数，但传入了 " + std::to_string(args.size()) + " 个",
                                filename_, (int)line, 0, ""});
    }
    enter();
    tick();
    MValuePtr ret = mvNull();
    try {
        Env env;
        for (size_t i = 0; i < def.params.size(); i++) env[def.params[i]] = args[i];
        lineHint_ = (int)line;
        execBlock(def.bodyList, &env, &ret);
    } catch (...) {
        leave();
        throw;
    }
    leave();
    return ret;
}

// ---------------------------------------------------------------- 官方宏
uint32_t MacroExpander::mkNode(NodeKind k, uint32_t line,
                               std::initializer_list<Slot> fields) {
    const uint32_t id = ast_->add(k, line);
    int i = 0;
    for (const Slot& s : fields) {
        if (i >= 6) break;
        ast_->set(id, i++, s);
    }
    return id;
}

uint32_t MacroExpander::mkIdent(const std::string& name) {
    return mkNode(NodeKind::Identifier, 1, {Slot::ofStr(ast_->intern(name))});
}

uint32_t MacroExpander::mkLitStr(const std::string& s) {
    return mkNode(NodeKind::Literal, 1, {Slot::ofStr(ast_->intern(s))});
}

uint32_t MacroExpander::mkLitInt(int64_t v) {
    return mkNode(NodeKind::Literal, 1, {Slot::ofInt(v)});
}

uint32_t MacroExpander::mkLitNull() { return mkNode(NodeKind::Literal, 1, {Slot::null()}); }

uint32_t MacroExpander::mkDict(
    std::initializer_list<std::pair<const char*, uint32_t>> pairs) {
    std::vector<Slot> entries;
    for (const auto& p : pairs) {
        const uint32_t eid = ast_->add(NodeKind::DictEntry, 1);
        ast_->set(eid, 0, Slot::ofNode(mkLitStr(p.first)));
        ast_->set(eid, 1, Slot::ofNode(p.second));
        entries.push_back(Slot::ofNode(eid));
    }
    return mkNode(NodeKind::Dict, 1, {Slot::ofList(ast_->list(std::move(entries)))});
}

uint32_t MacroExpander::mkArray(std::initializer_list<uint32_t> items) {
    std::vector<Slot> v;
    for (uint32_t id : items) v.push_back(Slot::ofNode(id));
    return mkNode(NodeKind::Array, 1, {Slot::ofList(ast_->list(std::move(v)))});
}

void MacroExpander::registerBuiltinMacros() {
    // ---- swap!(a, b) ----
    {
        const uint32_t idxName = mkNode(
            NodeKind::ArrayIndex, 1,
            {Slot::ofStr(ast_->intern("a")), Slot::ofNode(mkLitStr("name"))});
        const uint32_t vd = mkNode(NodeKind::VarDeclaration, 1,
                                   {Slot::ofStr(ast_->intern("_m_t")),
                                    Slot::ofNode(idxName)});
        const uint32_t d1 =
            mkDict({{"kind", mkLitStr("var_declaration")},
                    {"name", mkLitStr("_m_swap_t")},
                    {"value", mkIdent("a")}});
        const uint32_t d2 = mkDict({{"kind", mkLitStr("assignment")},
                                    {"name", mkIdent("_m_t")},
                                    {"value", mkIdent("b")}});
        const uint32_t d3 = mkDict(
            {{"kind", mkLitStr("assignment")},
             {"name", mkNode(NodeKind::ArrayIndex, 1,
                             {Slot::ofStr(ast_->intern("b")),
                              Slot::ofNode(mkLitStr("name"))})},
             {"value", mkDict({{"kind", mkLitStr("identifier")},
                               {"name", mkLitStr("_m_swap_t")}})}});
        const uint32_t arr = mkArray({d1, d2, d3});
        const uint32_t ret = mkNode(NodeKind::ReturnStatement, 1, {Slot::ofNode(arr)});
        MacroDef def;
        def.params = {"a", "b"};
        def.bodyList = ast_->list({Slot::ofNode(vd), Slot::ofNode(ret)});
        macros_["swap"] = def;
    }
    // ---- unless!(cond) { body } ----
    {
        const uint32_t emptyArr = mkArray({});
        const uint32_t elseClause =
            mkDict({{"kind", mkLitStr("else_clause")}, {"block", mkIdent("body")}});
        const uint32_t ifNode =
            mkDict({{"kind", mkLitStr("if_statement")},
                    {"cond", mkIdent("cond")},
                    {"then", emptyArr},
                    {"eif", mkLitNull()},
                    {"else", elseClause}});
        const uint32_t arr = mkArray({ifNode});
        const uint32_t ret = mkNode(NodeKind::ReturnStatement, 1, {Slot::ofNode(arr)});
        MacroDef def;
        def.params = {"cond", "body"};
        def.bodyList = ast_->list({Slot::ofNode(ret)});
        macros_["unless"] = def;
    }
}

void MacroExpander::collectMacros(uint32_t root) {
    registerBuiltinMacros();
    const Node rn = ast_->nodeAt(root);
    if (rn.kind != NodeKind::Start || rn.f[0].tag != Slot::Tag::List) return;
    std::vector<Slot> kept;
    for (const Slot& s : ast_->listAt(rn.f[0].idx)) {
        if (s.tag != Slot::Tag::Node) {
            kept.push_back(s);
            continue;
        }
        const Node st = ast_->nodeAt(s.idx);
        if (st.kind != NodeKind::MacroDeclaration) {
            kept.push_back(s);
            continue;
        }
        const std::string name = ast_->strAt(st.f[0].idx);
        if (macros_.count(name)) {
            throw CompileError(Diag{4000, Level::Error,
                                    "宏 '" + name +
                                        "' 已定义（宏名不可重复定义，官方宏 swap/unless "
                                        "亦不可遮蔽）",
                                    filename_, (int)st.line, 0, ""});
        }
        MacroDef def;
        if (st.f[1].tag == Slot::Tag::List) {
            for (const Slot& p : ast_->listAt(st.f[1].idx)) {
                if (p.tag == Slot::Tag::Str) def.params.push_back(ast_->strAt(p.idx));
            }
        }
        def.bodyList = st.f[2].tag == Slot::Tag::List ? st.f[2].idx : UINT32_MAX;
        macros_[name] = def;
    }
    ast_->set(root, 0, Slot::ofList(ast_->list(std::move(kept))));
}

// ---------------------------------------------------------------- 展开器
uint32_t MacroExpander::walkBlock(uint32_t listId) {
    std::vector<Slot> out;
    for (const Slot& s : ast_->listAt(listId)) {
        if (s.tag != Slot::Tag::Node) {
            out.push_back(s);
            continue;
        }
        tick();
        for (uint32_t id : walkStmt(s.idx)) out.push_back(Slot::ofNode(id));
    }
    return ast_->list(std::move(out));
}

std::vector<uint32_t> MacroExpander::walkStmt(uint32_t stmtId) {
    const Node n = ast_->nodeAt(stmtId);
    if (n.kind == NodeKind::MacroCallStatement) return expandCallStmt(n.f[0].idx);
    if (n.kind == NodeKind::MacroCall) return expandCallStmt(stmtId);
    const uint32_t r = rewriteNode(stmtId);
    return {r ? r : stmtId};
}

std::vector<uint32_t> MacroExpander::expandCallStmt(uint32_t callId) {
    const Node call = ast_->nodeAt(callId);
    const uint32_t line = call.line;
    ExpandResult r = expandCall(callId, true);
    if (r.isList) return r.list;
    const Node n = ast_->nodeAt(r.node);
    if (n.kind == NodeKind::FunctionCall) {
        const uint32_t fcs = ast_->add(NodeKind::FunctionCallStatement, line ? line : 1);
        ast_->set(fcs, 0, Slot::ofNode(r.node));
        const uint32_t list = ast_->list({Slot::ofNode(fcs)});
        const uint32_t walked = walkBlock(list);
        std::vector<uint32_t> out;
        for (const Slot& s : ast_->listAt(walked)) {
            if (s.tag == Slot::Tag::Node) out.push_back(s.idx);
        }
        return out;
    }
    const std::string mname = call.f[0].tag == Slot::Tag::Str ? ast_->strAt(call.f[0].idx) : "";
    throw CompileError(Diag{4000, Level::Error,
                            "宏 '" + mname +
                                "' 展开为表达式，不能单独作为语句（用 var 接住结果，或让宏返回语句块）",
                            filename_, (int)line, 0, ""});
}

MacroExpander::ExpandResult MacroExpander::expandCall(uint32_t callId,
                                                      bool statementPos) {
    const Node call = ast_->nodeAt(callId);
    const std::string mname = ast_->strAt(call.f[0].idx);
    const uint32_t line = call.line ? call.line : lineHint_;
    std::vector<MValuePtr> args;
    if (call.f[1].tag == Slot::Tag::List) {
        for (const Slot& a : ast_->listAt(call.f[1].idx)) {
            if (a.tag == Slot::Tag::Node) args.push_back(astToValue(a.idx));
        }
    }
    if (call.f[2].tag == Slot::Tag::List) args.push_back(astListToValue(call.f[2].idx));
    auto it = macros_.find(mname);
    if (it == macros_.end()) {
        throw CompileError(Diag{4000, Level::Error,
                                "宏 '" + mname + "' 未定义（name!() 调用只解析编译期宏）",
                                filename_, (int)line, 0, ""});
    }
    if (args.size() != it->second.params.size()) {
        throw CompileError(Diag{4000, Level::Error,
                                "宏 '" + mname + "' 需要 " +
                                    std::to_string(it->second.params.size()) +
                                    " 个参数，但传入了 " + std::to_string(args.size()) + " 个",
                                filename_, (int)line, 0, ""});
    }
    if (mname == "swap") {
        int i = 0;
        if (call.f[1].tag == Slot::Tag::List) {
            for (const Slot& a : ast_->listAt(call.f[1].idx)) {
                if (a.tag != Slot::Tag::Node ||
                    ast_->nodeAt(a.idx).kind != NodeKind::Identifier) {
                    throw CompileError(Diag{4000, Level::Error,
                                            "宏 'swap' 第 " + std::to_string(i + 1) +
                                                " 个实参必须是标识符（swap! 只交换变量）",
                                            filename_, (int)line, 0, ""});
                }
                i++;
            }
        }
    }
    MValuePtr value = runMacro(mname, args, line);
    if (value->kind == MValue::Kind::Array) {
        if (!statementPos) {
            throw CompileError(Diag{4000, Level::Error,
                                    "宏 '" + mname + "' 返回语句块，不能用于表达式位置",
                                    filename_, (int)line, 0, ""});
        }
        std::vector<Slot> stmts;
        for (const MValuePtr& v : value->arr) {
            lineHint_ = (int)line;
            Slot st = valueToAst(v);
            if (st.tag == Slot::Tag::Node) fillLines(st.idx);
            stmts.push_back(st);
        }
        const uint32_t list = ast_->list(std::move(stmts));
        const uint32_t walked = walkBlock(list);
        ExpandResult r;
        r.isList = true;
        for (const Slot& s : ast_->listAt(walked)) {
            if (s.tag == Slot::Tag::Node) r.list.push_back(s.idx);
        }
        return r;
    }
    lineHint_ = (int)line;
    Slot node = valueToAst(value);
    uint32_t out = node.idx;
    if (node.tag == Slot::Tag::Node) {
        fillLines(node.idx);
        const uint32_t got = rewriteNode(node.idx);
        if (got) out = got;
    }
    ExpandResult r;
    r.node = out;
    return r;
}

uint32_t MacroExpander::rewriteList(uint32_t listId) {
    bool changed = false;
    std::vector<Slot> out;
    for (const Slot& s : ast_->listAt(listId)) {
        if (s.tag == Slot::Tag::List) {
            const uint32_t got = rewriteList(s.idx);
            if (got != UINT32_MAX) {
                out.push_back(Slot::ofList(got));
                changed = true;
            } else {
                out.push_back(s);
            }
        } else if (s.tag == Slot::Tag::Node) {
            std::vector<uint32_t> got = rewriteItem(s.idx);
            if (got.empty()) {
                out.push_back(s);
            } else {
                for (uint32_t id : got) out.push_back(Slot::ofNode(id));
                changed = true;
            }
        } else {
            out.push_back(s);
        }
    }
    return changed ? ast_->list(std::move(out)) : UINT32_MAX;
}

std::vector<uint32_t> MacroExpander::rewriteItem(uint32_t nodeId) {
    const Node n = ast_->nodeAt(nodeId);
    // macro_call_statement 的内嵌 call 在 f[0]；expandCallStmt 收的是 call 节点。
    if (n.kind == NodeKind::MacroCallStatement) return expandCallStmt(n.f[0].idx);
    const uint32_t got = rewriteNode(nodeId);
    return got ? std::vector<uint32_t>{got} : std::vector<uint32_t>{};
}

uint32_t MacroExpander::rewriteNode(uint32_t nodeId) {
    const Node n = ast_->nodeAt(nodeId);
    if (n.kind == NodeKind::MacroCall) {
        ExpandResult r = expandCall(nodeId, false);
        if (r.isList) {
            throw CompileError(Diag{4000, Level::Error,
                                    "宏展开为语句块，不能用于表达式位置", filename_,
                                    (int)n.line, 0, ""});
        }
        return r.node;
    }
    const int count = kindFieldCount(n.kind);
    bool changed = false;
    std::vector<Slot> fields;
    for (int i = 0; i < count; i++) {
        const Slot& s = n.f[i];
        const char* nm = kindFieldName(n.kind, i);
        if (isNameField(nm) || s.tag == Slot::Tag::Null || s.tag == Slot::Tag::Int ||
            s.tag == Slot::Tag::Float || s.tag == Slot::Tag::Bool ||
            s.tag == Slot::Tag::Str || s.tag == Slot::Tag::BigInt ||
            s.tag == Slot::Tag::Bytes) {
            fields.push_back(s);
            continue;
        }
        if (s.tag == Slot::Tag::Node) {
            std::vector<uint32_t> got = rewriteItem(s.idx);
            if (got.empty()) {
                fields.push_back(s);
            } else if (got.size() == 1) {
                fields.push_back(Slot::ofNode(got[0]));
                changed = true;
            } else {
                throw CompileError(Diag{4000, Level::Error,
                                        "语句块展开出现在表达式字段（kind=" +
                                            std::string(kindName(n.kind)) + "）",
                                        filename_, (int)n.line, 0, ""});
            }
        } else {
            const uint32_t got = rewriteList(s.idx);
            if (got != UINT32_MAX) {
                fields.push_back(Slot::ofList(got));
                changed = true;
            } else {
                fields.push_back(s);
            }
        }
    }
    if (!changed) return 0;
    const uint32_t id = ast_->add(n.kind, n.line);
    for (int i = 0; i < count; i++) ast_->set(id, i, fields[(size_t)i]);
    // 【F-PARAMS】影子字段搬运（形参表的可变参下标 / 必填个数）。nfields 之外
    // 的槽不进 dump/结构比较，重建节点若不搬就丢糖 —— 只有带糖节点需要搬。
    if (n.f[4].tag != Slot::Tag::Null) {
        ast_->setShadow(id, 4, n.f[4]);
        ast_->setShadow(id, 5, n.f[5]);
    }
    return id;
}

void MacroExpander::fillLines(uint32_t nodeId) {
    if (!lineHint_) return;
    const Node n = ast_->nodeAt(nodeId);
    if (n.line == 0) ast_->setLine(nodeId, lineHint_);
    const int count = kindFieldCount(n.kind);
    for (int i = 0; i < count; i++) {
        const Slot s = n.f[i];
        if (s.tag == Slot::Tag::Node) fillLines(s.idx);
        else if (s.tag == Slot::Tag::List) fillLinesList(s.idx);
    }
}

void MacroExpander::fillLinesList(uint32_t listId) {
    for (const Slot& s : ast_->listAt(listId)) {
        if (s.tag == Slot::Tag::Node) fillLines(s.idx);
        else if (s.tag == Slot::Tag::List) fillLinesList(s.idx);
    }
}

bool hasMacroNodes(Ast* ast, uint32_t root) {
    const Node n = ast->nodeAt(root);
    if (n.kind == NodeKind::MacroDeclaration || n.kind == NodeKind::MacroCall ||
        n.kind == NodeKind::MacroCallStatement)
        return true;
    const int count = kindFieldCount(n.kind);
    for (int i = 0; i < count; i++) {
        const Slot s = n.f[i];
        if (s.tag == Slot::Tag::Node && hasMacroNodes(ast, s.idx)) return true;
        if (s.tag == Slot::Tag::List) {
            for (const Slot& x : ast->listAt(s.idx)) {
                if (x.tag == Slot::Tag::Node && hasMacroNodes(ast, x.idx)) return true;
            }
        }
    }
    return false;
}

uint32_t MacroExpander::expand(uint32_t root) {
    if (!hasMacroNodes(ast_, root)) return root;
    collectMacros(root);
    const Node rn = ast_->nodeAt(root);
    if (rn.kind == NodeKind::Start && rn.f[0].tag == Slot::Tag::List) {
        const uint32_t newList = walkBlock(rn.f[0].idx);
        ast_->set(root, 0, Slot::ofList(newList));
    }
    return root;
}

}  // namespace qotc
