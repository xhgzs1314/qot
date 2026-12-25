#include "qotc/ast.h"

#include <cstring>

namespace qotc {

namespace {

struct KindMeta {
    const char* name;
    int fields;
    const char* f0;
    const char* f1;
    const char* f2;
    const char* f3;
    const char* f4 = nullptr;
    const char* f5 = nullptr;
};

// 顺序必须与 NodeKind 一致。fields 不含 line；字段名与 Python
// qot_macro.NODE_FIELDS 逐项对应（宏按名读写节点）。
const KindMeta kKindMeta[(int)NodeKind::KindCount] = {
    {"start", 1, "statements", nullptr, nullptr, nullptr},
    {"annotation", 1, "text", nullptr, nullptr, nullptr},
    {"require_statement", 1, "lib", nullptr, nullptr, nullptr},
    {"try_statement", 3, "body", "catch_var", "catch_body", nullptr},
    {"throw_statement", 1, "value", nullptr, nullptr, nullptr},
    {"lambda_expr", 2, "params", "expr", nullptr, nullptr},
    {"dict", 1, "entries", nullptr, nullptr, nullptr},
    {"dict_entry", 2, nullptr, nullptr, nullptr, nullptr},
    {"dict_declaration", 2, "name", "entries", nullptr, nullptr},
    {"var_declaration", 2, "name", "value", nullptr, nullptr},
    {"const_declaration", 2, "name", "value", nullptr, nullptr},
    {"binary_op", 3, "op", "left", "right", nullptr},
    {"class_declaration", 2, "name", "members", nullptr, nullptr},
    {"field", 2, "name", "init", nullptr, nullptr},
    {"method", 4, "ret_type", "name", "params", "body"},
    {"field_access", 2, "obj", "name", nullptr, nullptr},
    {"field_assignment", 3, "obj", "name", "value", nullptr},
    {"array_index", 2, "name", "index", nullptr, nullptr},
    {"array_index_chain", 2, "base", "index", nullptr, nullptr},
    {"array_assignment", 2, "target", "value", nullptr, nullptr},
    {"assignment", 2, "name", "value", nullptr, nullptr},
    {"function_call_statement", 1, "call", nullptr, nullptr, nullptr},
    {"array_declaration", 2, "name", "elements", nullptr, nullptr},
    {"function_call", 2, "name", "args", nullptr, nullptr},
    {"function_ref", 2, "name", "args", nullptr, nullptr},
    {"ternary_expr", 3, "cond", "then", "else", nullptr},
    {"for_statement", 3, "var", "range", "body", nullptr},
    {"range_expr", 3, "start", "end", "step", nullptr},
    {"stepped_expr", 2, "base", "step", nullptr, nullptr},
    {"return_statement", 1, "value", nullptr, nullptr, nullptr},
    {"func_declaration", 4, "ret_type", "name", "params", "body"},
    {"method_call", 3, "receiver", "name", "args", nullptr},
    {"method_call_statement", 1, "call", nullptr, nullptr, nullptr},
    {"literal", 1, "value", nullptr, nullptr, nullptr},
    {"identifier", 1, "name", nullptr, nullptr, nullptr},
    {"parenthesized", 1, "expr", nullptr, nullptr, nullptr},
    {"array", 1, "elements", nullptr, nullptr, nullptr},
    {"unary_op", 2, "op", "expr", nullptr, nullptr},
    {"static_method_call", 3, "module", "name", "args", nullptr},
    {"static_method_call_statement", 1, "call", nullptr, nullptr, nullptr},
    {"macro_declaration", 3, "name", "params", "body", nullptr},
    {"macro_call", 3, "name", "args", "block", nullptr},
    {"macro_call_statement", 1, "call", nullptr, nullptr, nullptr},
    {"if_statement", 4, "cond", "then", "eif", "else"},
    {"eif_clause", 2, "cond", "then", nullptr, nullptr},
    {"else_clause", 1, "block", nullptr, nullptr, nullptr},
    {"while_statement", 2, "cond", "body", nullptr, nullptr},
    {"stop_statement", 0, nullptr, nullptr, nullptr, nullptr},
    {"continue_statement", 0, nullptr, nullptr, nullptr, nullptr},
    // 【F-FINALLY】try {...} [catch [...]] finally {...}
    {"try_finally_statement", 4, "body", "catch_var", "catch_body", "finally"},
    // 【可鉴符】静态原生域节点。
    {"typed_var_declaration", 3, "type", "name", "value", nullptr},
    {"typed_func_declaration", 6, "ret_type", "name", "param_types", "params", "body"},
};

}  // namespace

const char* kindName(NodeKind k) {
    const int idx = (int)k;
    if (idx < 0 || idx >= (int)NodeKind::KindCount) return "unknown";
    return kKindMeta[idx].name;
}

int kindFieldCount(NodeKind k) {
    const int idx = (int)k;
    if (idx < 0 || idx >= (int)NodeKind::KindCount) return 0;
    return kKindMeta[idx].fields;
}

const char* kindFieldName(NodeKind k, int index) {
    const int idx = (int)k;
    if (idx < 0 || idx >= (int)NodeKind::KindCount) return nullptr;
    if (index < 0 || index >= 6) return nullptr;
    switch (index) {
        case 0: return kKindMeta[idx].f0;
        case 1: return kKindMeta[idx].f1;
        case 2: return kKindMeta[idx].f2;
        case 3: return kKindMeta[idx].f3;
        case 4: return kKindMeta[idx].f4;
        default: return kKindMeta[idx].f5;
    }
}

NodeKind kindFromName(const char* name) {
    if (!name) return NodeKind::KindCount;
    for (int i = 0; i < (int)NodeKind::KindCount; i++) {
        if (std::strcmp(kKindMeta[i].name, name) == 0) return (NodeKind)i;
    }
    return NodeKind::KindCount;
}

uint32_t Ast::add(NodeKind kind, uint32_t line) {
    Node n;
    n.kind = kind;
    n.nfields = (uint8_t)kindFieldCount(kind);
    n.line = line;
    nodes_.push_back(n);
    return (uint32_t)(nodes_.size() - 1);
}

void Ast::set(uint32_t node, int index, Slot v) {
    Node& n = nodes_[node];
    if (index < 0 || index >= (int)n.nfields) return;
    n.f[index] = v;
}

uint32_t Ast::list(std::vector<Slot> items) {
    lists_.push_back(std::move(items));
    return (uint32_t)(lists_.size() - 1);
}

uint32_t Ast::intern(const std::string& s) {
    auto it = strIndex_.find(s);
    if (it != strIndex_.end()) return it->second;
    const uint32_t id = (uint32_t)strings_.size();
    strings_.push_back(s);
    strIndex_.emplace(s, id);
    return id;
}

uint32_t Ast::appendString(const std::string& s) {
    const uint32_t id = (uint32_t)strings_.size();
    strings_.push_back(s);
    strIndex_.emplace(s, id);
    return id;
}

void Ast::setString(uint32_t id, const std::string& s) {
    if (id >= strings_.size()) return;
    auto it = strIndex_.find(strings_[id]);
    if (it != strIndex_.end() && it->second == id) strIndex_.erase(it);
    strings_[id] = s;
    strIndex_.emplace(s, id);
}

std::string quoteDumpString(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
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
    out.push_back('"');
    return out;
}

void Ast::dumpSlot(std::string* out, const Slot& s, bool withLine) const {
    switch (s.tag) {
        case Slot::Tag::Node:
            dumpNode(out, s.idx, withLine);
            break;
        case Slot::Tag::List: {
            out->push_back('[');
            const std::vector<Slot>& items = lists_[s.idx];
            for (size_t i = 0; i < items.size(); i++) {
                if (i) out->push_back(' ');
                dumpSlot(out, items[i], withLine);
            }
            out->push_back(']');
            break;
        }
        case Slot::Tag::Str:
            *out += quoteDumpString(strings_[s.idx]);
            break;
        case Slot::Tag::Bytes:
            out->push_back('b');
            *out += quoteDumpString(strings_[s.idx]);
            break;
        case Slot::Tag::Int:
            *out += std::to_string(s.ival);
            break;
        case Slot::Tag::BigInt:
            *out += strings_[s.idx];
            break;
        case Slot::Tag::Float:
            *out += pyReprDouble(s.fval);
            break;
        case Slot::Tag::Bool:
            *out += s.ival ? "true" : "false";
            break;
        case Slot::Tag::Null:
            *out += "null";
            break;
    }
}

void Ast::dumpNode(std::string* out, uint32_t id, bool withLine) const {
    const Node& n = nodes_[id];
    out->push_back('(');
    *out += kindName(n.kind);
    if (withLine && n.line > 0) {
        out->push_back('@');
        *out += std::to_string(n.line);
    }
    for (int i = 0; i < (int)n.nfields; i++) {
        out->push_back(' ');
        dumpSlot(out, n.f[i], withLine);
    }
    out->push_back(')');
}

std::string Ast::dump(uint32_t rootId, bool withLine) const {
    std::string out;
    dumpNode(&out, rootId, withLine);
    out.push_back('\n');
    return out;
}

}  // namespace qotc
