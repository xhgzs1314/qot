#include "qotc/proto.h"

#include <algorithm>
#include <cstring>

namespace qotc {

namespace {

const char* kArithDunder[6][2] = {
    {"+", "__add__"}, {"-", "__sub__"}, {"*", "__mul__"},
    {"/", "__div__"}, {"%", "__mod__"}, {"==", "__eq__"},
};

bool isSameTypeDunder(const std::string& m) {
    return m == "__add__" || m == "__sub__" || m == "__mul__" || m == "__div__" ||
           m == "__mod__";
}

const char* arithDunderFor(const std::string& op) {
    for (const auto& kv : kArithDunder) {
        if (op == kv[0]) return kv[1];
    }
    return nullptr;
}

}  // namespace

Slot strSlot(Ast* ast, const std::string& s) { return Slot::ofStr(ast->intern(s)); }

std::string ProtoBinder::tmpName(const std::string& stem) {
    tmpCounter_++;
    return "__gs_" + stem + "_" + std::to_string(tmpCounter_);
}

uint32_t ProtoBinder::mcall(uint32_t recv, const std::string& mname,
                            std::initializer_list<Slot> args) {
    std::vector<Slot> v(args);
    const uint32_t id = ast_->add(NodeKind::MethodCall, 0);
    ast_->set(id, 0, Slot::ofNode(recv));
    ast_->set(id, 1, strSlot(ast_, mname));
    ast_->set(id, 2, Slot::ofList(ast_->list(std::move(v))));
    return id;
}

void ProtoBinder::collectClasses(uint32_t root) {
    const Node rn = ast_->nodeAt(root);
    if (rn.kind != NodeKind::Start || rn.f[0].tag != Slot::Tag::List) return;
    for (const Slot& s : ast_->listAt(rn.f[0].idx)) {
        if (s.tag != Slot::Tag::Node) continue;
        const Node st = ast_->nodeAt(s.idx);
        if (st.kind != NodeKind::ClassDeclaration) continue;
        ClassInfo info;
        info.name = ast_->strAt(st.f[0].idx);
        if (st.f[1].tag == Slot::Tag::List) {
            for (const Slot& ms : ast_->listAt(st.f[1].idx)) {
                if (ms.tag != Slot::Tag::Node) continue;
                const Node m = ast_->nodeAt(ms.idx);
                if (m.kind == NodeKind::Field) {
                    info.fields.push_back(ast_->strAt(m.f[0].idx));
                } else if (m.kind == NodeKind::Method) {
                    info.methods.insert(ast_->strAt(m.f[1].idx));
                }
            }
        }
        classes_[info.name] = std::move(info);
    }
}

bool ProtoBinder::anyDunder() const {
    static const std::unordered_set<std::string> kDunders = {
        "__add__", "__sub__",   "__mul__",     "__div__",     "__mod__",
        "__eq__",  "__index_get", "__index_set", "__for_keys", "__iter_len",
        "__to_str"};
    for (const auto& kv : classes_) {
        for (const std::string& m : kv.second.methods) {
            if (kDunders.count(m)) return true;
        }
    }
    return false;
}

std::string ProtoBinder::staticTypeOf(uint32_t exprId) {
    const Node e = ast_->nodeAt(exprId);
    if (e.kind == NodeKind::FunctionCall) {
        const std::string name = ast_->strAt(e.f[0].idx);
        if (classes_.count(name)) return name;
        return std::string();
    }
    if (e.kind == NodeKind::Parenthesized) {
        return e.f[0].tag == Slot::Tag::Node ? staticTypeOf(e.f[0].idx) : std::string();
    }
    return std::string();
}

void ProtoBinder::collectFieldInits(const std::string& cname, uint32_t membersList) {
    auto it = classes_.find(cname);
    if (it == classes_.end() || membersList == UINT32_MAX) return;
    for (const Slot& ms : ast_->listAt(membersList)) {
        if (ms.tag != Slot::Tag::Node) continue;
        const Node m = ast_->nodeAt(ms.idx);
        if (m.kind != NodeKind::Field) continue;
        if (m.f[1].tag != Slot::Tag::Node) continue;
        const std::string t = staticTypeOf(m.f[1].idx);
        if (!t.empty()) it->second.fieldTypes[ast_->strAt(m.f[0].idx)] = t;
    }
}

void ProtoBinder::scanFieldWritesStmts(uint32_t stmtsList, const Scope& /*scope*/,
                                       ClassInfo* info) {
    if (stmtsList == UINT32_MAX) return;
    for (const Slot& s : ast_->listAt(stmtsList)) {
        if (s.tag != Slot::Tag::Node) continue;
        const Node st = ast_->nodeAt(s.idx);
        if (st.kind == NodeKind::FieldAssignment) {
            if (st.f[0].tag == Slot::Tag::Node) {
                const Node obj = ast_->nodeAt(st.f[0].idx);
                if (obj.kind == NodeKind::Identifier &&
                    ast_->strAt(obj.f[0].idx) == "this" &&
                    st.f[2].tag == Slot::Tag::Node) {
                    const std::string t = staticTypeOf(st.f[2].idx);
                    if (!t.empty()) info->fieldTypes[ast_->strAt(st.f[1].idx)] = t;
                }
            }
        } else if (st.kind == NodeKind::IfStatement || st.kind == NodeKind::WhileStatement ||
                   st.kind == NodeKind::ForStatement) {
            for (uint32_t i = 1; i < st.nfields; i++) {
                const Slot& part = st.f[i];
                if (part.tag == Slot::Tag::List) {
                    scanFieldWritesStmts(part.idx, Scope(), info);
                } else if (part.tag == Slot::Tag::Node) {
                    const Node pn = ast_->nodeAt(part.idx);
                    if (pn.f[0].tag == Slot::Tag::List) {
                        scanFieldWritesStmts(pn.f[0].idx, Scope(), info);
                    }
                }
            }
        } else if (st.kind == NodeKind::FuncDeclaration ||
                   st.kind == NodeKind::TryStatement) {
            for (uint32_t i = 1; i < st.nfields; i++) {
                const Slot& part = st.f[i];
                if (part.tag == Slot::Tag::List) {
                    scanFieldWritesStmts(part.idx, Scope(), info);
                }
            }
        }
    }
}

void ProtoBinder::scanMethodFieldWrites(const std::string& cname, uint32_t membersList) {
    auto it = classes_.find(cname);
    if (it == classes_.end() || membersList == UINT32_MAX) return;
    for (const Slot& ms : ast_->listAt(membersList)) {
        if (ms.tag != Slot::Tag::Node) continue;
        const Node m = ast_->nodeAt(ms.idx);
        if (m.kind != NodeKind::Method) continue;
        Scope scope;
        scope["this"] = cname;
        if (m.f[2].tag == Slot::Tag::List) {
            for (const Slot& p : ast_->listAt(m.f[2].idx)) {
                if (p.tag == Slot::Tag::Str) scope[ast_->strAt(p.idx)] = "";
            }
        }
        if (m.f[3].tag == Slot::Tag::List) {
            scanFieldWritesStmts(m.f[3].idx, scope, &it->second);
        }
    }
}

// ---------------------------------------------------------------- 语句改写
uint32_t ProtoBinder::rwBlock(uint32_t stmtsList, Scope* scope) {
    std::vector<Slot> out;
    if (stmtsList != UINT32_MAX) {
        for (const Slot& s : ast_->listAt(stmtsList)) {
            if (s.tag != Slot::Tag::Node) continue;
            std::vector<uint32_t> got = rwStmt(s.idx, scope);
            for (uint32_t id : got) out.push_back(Slot::ofNode(id));
        }
    }
    return ast_->list(std::move(out));
}

uint32_t ProtoBinder::rwEif(uint32_t eifList, Scope* scope) {
    if (eifList == UINT32_MAX) return eifList;
    std::vector<Slot> out;
    for (const Slot& e : ast_->listAt(eifList)) {
        if (e.tag != Slot::Tag::Node) continue;
        const Node en = ast_->nodeAt(e.idx);
        ExprResult cond = en.f[0].tag == Slot::Tag::Node ? rwExpr(en.f[0].idx, scope)
                                                         : ExprResult{en.f[0].idx, ""};
        uint32_t block = rwBlock(en.f[1].tag == Slot::Tag::List ? en.f[1].idx : UINT32_MAX,
                                 scope);
        const uint32_t id = ast_->add(NodeKind::EifClause, 0);
        ast_->set(id, 0, Slot::ofNode(cond.node));
        ast_->set(id, 1, Slot::ofList(block));
        out.push_back(Slot::ofNode(id));
    }
    return ast_->list(std::move(out));
}

std::vector<uint32_t> ProtoBinder::rwArrayAssign(uint32_t stmtId, Scope* scope) {
    const Node st = ast_->nodeAt(stmtId);
    const Slot target = st.f[0];
    if (target.tag != Slot::Tag::Node) return {stmtId};
    const Node tn = ast_->nodeAt(target.idx);
    if (tn.kind != NodeKind::ArrayIndex) return {stmtId};
    const std::string name = ast_->strAt(tn.f[0].idx);
    auto scopeIt = scope->find(name);
    const std::string cls = scopeIt != scope->end() ? scopeIt->second : std::string();
    auto infoIt = classes_.find(cls);
    if (cls.empty() || infoIt == classes_.end() || !infoIt->second.has("__index_set")) {
        ExprResult val = rwExpr(st.f[1].idx, scope);
        const uint32_t id = ast_->add(NodeKind::ArrayAssignment, 0);
        ast_->set(id, 0, target);
        ast_->set(id, 1, Slot::ofNode(val.node));
        return {id};
    }
    ExprResult idx = rwExpr(tn.f[1].idx, scope);
    ExprResult val = rwExpr(st.f[1].idx, scope);
    const uint32_t recv = ast_->add(NodeKind::Identifier, 0);
    ast_->set(recv, 0, strSlot(ast_, name));
    const uint32_t call = mcall(recv, "__index_set",
                                {Slot::ofNode(idx.node), Slot::ofNode(val.node)});
    const uint32_t mcs = ast_->add(NodeKind::MethodCallStatement, 0);
    ast_->set(mcs, 0, Slot::ofNode(call));
    return {mcs};
}

std::vector<uint32_t> ProtoBinder::rwFor(uint32_t stmtId, Scope* scope) {
    const Node st = ast_->nodeAt(stmtId);
    const std::string var = ast_->strAt(st.f[0].idx);
    const Slot rng = st.f[1];
    const uint32_t bodyList = st.f[2].tag == Slot::Tag::List ? st.f[2].idx : UINT32_MAX;

    if (rng.tag == Slot::Tag::Node &&
        ast_->nodeAt(rng.idx).kind == NodeKind::SteppedExpr) {
        const Node rn = ast_->nodeAt(rng.idx);
        ExprResult base = rwExpr(rn.f[0].idx, scope);
        uint32_t newBase = base.node;
        auto it = classes_.find(base.type);
        if (!base.type.empty() && it != classes_.end()) {
            if (it->second.has("__for_keys")) {
                newBase = mcall(base.node, "__for_keys", {});
            } else if (it->second.has("__iter_len")) {
                newBase = mcall(base.node, "__iter_len", {});
            }
        }
        ExprResult step = rwExpr(rn.f[1].idx, scope);
        const uint32_t nrange = ast_->add(NodeKind::SteppedExpr, 0);
        ast_->set(nrange, 0, Slot::ofNode(newBase));
        ast_->set(nrange, 1, Slot::ofNode(step.node));
        const uint32_t nbody = rwBlock(bodyList, scope);
        (*scope)[var] = "";
        const uint32_t id = ast_->add(NodeKind::ForStatement, 0);
        ast_->set(id, 0, strSlot(ast_, var));
        ast_->set(id, 1, Slot::ofNode(nrange));
        ast_->set(id, 2, Slot::ofList(nbody));
        return {id};
    }
    if (rng.tag == Slot::Tag::Node && ast_->nodeAt(rng.idx).kind == NodeKind::RangeExpr) {
        const Node rn = ast_->nodeAt(rng.idx);
        ExprResult s = rwExpr(rn.f[0].idx, scope);
        ExprResult e = rwExpr(rn.f[1].idx, scope);
        const uint32_t nrange = ast_->add(NodeKind::RangeExpr, 0);
        ast_->set(nrange, 0, Slot::ofNode(s.node));
        ast_->set(nrange, 1, Slot::ofNode(e.node));
        ast_->set(nrange, 2, rn.f[2]);
        const uint32_t nbody = rwBlock(bodyList, scope);
        (*scope)[var] = "";
        const uint32_t id = ast_->add(NodeKind::ForStatement, 0);
        ast_->set(id, 0, strSlot(ast_, var));
        ast_->set(id, 1, Slot::ofNode(nrange));
        ast_->set(id, 2, Slot::ofList(nbody));
        return {id};
    }

    ExprResult expr = rwExpr(rng.idx, scope);
    auto it = classes_.find(expr.type);
    if (expr.type.empty() || it == classes_.end()) {
        const uint32_t nbody = rwBlock(bodyList, scope);
        (*scope)[var] = "";
        const uint32_t id = ast_->add(NodeKind::ForStatement, 0);
        ast_->set(id, 0, strSlot(ast_, var));
        ast_->set(id, 1, Slot::ofNode(expr.node));
        ast_->set(id, 2, Slot::ofList(nbody));
        return {id};
    }
    if (it->second.has("__for_keys")) {
        const uint32_t nrange = mcall(expr.node, "__for_keys", {});
        const uint32_t nbody = rwBlock(bodyList, scope);
        (*scope)[var] = "";
        const uint32_t id = ast_->add(NodeKind::ForStatement, 0);
        ast_->set(id, 0, strSlot(ast_, var));
        ast_->set(id, 1, Slot::ofNode(nrange));
        ast_->set(id, 2, Slot::ofList(nbody));
        return {id};
    }
    if (it->second.has("__iter_len")) {
        if (it->second.has("__index_get")) {
            const std::string seq = tmpName("seq");
            const std::string lim = tmpName("lim");
            const std::string idxv = tmpName("idx");
            const uint32_t recv = ast_->add(NodeKind::Identifier, 0);
            ast_->set(recv, 0, strSlot(ast_, seq));
            const uint32_t recv2 = ast_->add(NodeKind::Identifier, 0);
            ast_->set(recv2, 0, strSlot(ast_, seq));
            const uint32_t idxId = ast_->add(NodeKind::Identifier, 0);
            ast_->set(idxId, 0, strSlot(ast_, idxv));
            const uint32_t elem = mcall(recv2, "__index_get", {Slot::ofNode(idxId)});
            const uint32_t vdSeq = ast_->add(NodeKind::VarDeclaration, 0);
            ast_->set(vdSeq, 0, strSlot(ast_, seq));
            ast_->set(vdSeq, 1, Slot::ofNode(expr.node));
            const uint32_t vdLim = ast_->add(NodeKind::VarDeclaration, 0);
            ast_->set(vdLim, 0, strSlot(ast_, lim));
            ast_->set(vdLim, 1, Slot::ofNode(mcall(recv, "__iter_len", {})));
            const uint32_t vdElem = ast_->add(NodeKind::VarDeclaration, 0);
            ast_->set(vdElem, 0, strSlot(ast_, var));
            ast_->set(vdElem, 1, Slot::ofNode(elem));
            const uint32_t inner = rwBlock(bodyList, scope);
            std::vector<Slot> nbody = {Slot::ofNode(vdElem)};
            for (const Slot& s : ast_->listAt(inner)) nbody.push_back(s);
            const uint32_t nbodyList = ast_->list(std::move(nbody));
            const uint32_t limId = ast_->add(NodeKind::Identifier, 0);
            ast_->set(limId, 0, strSlot(ast_, lim));
            const uint32_t nfor = ast_->add(NodeKind::ForStatement, 0);
            ast_->set(nfor, 0, strSlot(ast_, idxv));
            ast_->set(nfor, 1, Slot::ofNode(limId));
            ast_->set(nfor, 2, Slot::ofList(nbodyList));
            (*scope)[var] = "";
            return {vdSeq, vdLim, nfor};
        }
        const uint32_t nrange = mcall(expr.node, "__iter_len", {});
        const uint32_t nbody = rwBlock(bodyList, scope);
        (*scope)[var] = "";
        const uint32_t id = ast_->add(NodeKind::ForStatement, 0);
        ast_->set(id, 0, strSlot(ast_, var));
        ast_->set(id, 1, Slot::ofNode(nrange));
        ast_->set(id, 2, Slot::ofList(nbody));
        return {id};
    }
    const uint32_t nbody = rwBlock(bodyList, scope);
    (*scope)[var] = "";
    const uint32_t id = ast_->add(NodeKind::ForStatement, 0);
    ast_->set(id, 0, strSlot(ast_, var));
    ast_->set(id, 1, Slot::ofNode(expr.node));
    ast_->set(id, 2, Slot::ofList(nbody));
    return {id};
}

std::vector<uint32_t> ProtoBinder::rwStmt(uint32_t stmtId, Scope* scope) {
    const Node st = ast_->nodeAt(stmtId);
    switch (st.kind) {
        case NodeKind::VarDeclaration:
        case NodeKind::ConstDeclaration:
        case NodeKind::Assignment: {
            ExprResult val = rwExpr(st.f[1].idx, scope);
            (*scope)[ast_->strAt(st.f[0].idx)] = val.type;
            const uint32_t id = ast_->add(st.kind, 0);
            ast_->set(id, 0, st.f[0]);
            ast_->set(id, 1, Slot::ofNode(val.node));
            return {id};
        }
        case NodeKind::TypedVarDeclaration: {
            ExprResult val = rwExpr(st.f[2].idx, scope);
            (*scope)[ast_->strAt(st.f[1].idx)] = ast_->strAt(st.f[0].idx);
            const uint32_t id = ast_->add(st.kind, 0);
            ast_->set(id, 0, st.f[0]);
            ast_->set(id, 1, st.f[1]);
            ast_->set(id, 2, Slot::ofNode(val.node));
            return {id};
        }
        case NodeKind::ArrayDeclaration:
        case NodeKind::DictDeclaration: {
            Slot elems = st.f[1];
            if (st.f[1].tag == Slot::Tag::List) {
                std::vector<Slot> v;
                for (uint32_t id : rwExprList(st.f[1].idx, scope)) {
                    v.push_back(Slot::ofNode(id));
                }
                elems = Slot::ofList(ast_->list(std::move(v)));
            }
            (*scope)[ast_->strAt(st.f[0].idx)] = "";
            const uint32_t id = ast_->add(st.kind, 0);
            ast_->set(id, 0, st.f[0]);
            ast_->set(id, 1, elems);
            return {id};
        }
        case NodeKind::ArrayAssignment:
            return rwArrayAssign(stmtId, scope);
        case NodeKind::FunctionCallStatement:
        case NodeKind::MethodCallStatement: {
            ExprResult call = rwExpr(st.f[0].idx, scope);
            const uint32_t id = ast_->add(st.kind, 0);
            ast_->set(id, 0, Slot::ofNode(call.node));
            return {id};
        }
        case NodeKind::IfStatement: {
            ExprResult cond = rwExpr(st.f[0].idx, scope);
            const uint32_t thenList =
                rwBlock(st.f[1].tag == Slot::Tag::List ? st.f[1].idx : UINT32_MAX, scope);
            const uint32_t eif =
                rwEif(st.f[2].tag == Slot::Tag::List ? st.f[2].idx : UINT32_MAX, scope);
            Slot els = st.f[3];
            if (els.tag == Slot::Tag::Node) {
                const Node en = ast_->nodeAt(els.idx);
                const uint32_t block =
                    rwBlock(en.f[0].tag == Slot::Tag::List ? en.f[0].idx : UINT32_MAX, scope);
                const uint32_t eid = ast_->add(NodeKind::ElseClause, 0);
                ast_->set(eid, 0, Slot::ofList(block));
                els = Slot::ofNode(eid);
            }
            const uint32_t id = ast_->add(NodeKind::IfStatement, 0);
            ast_->set(id, 0, Slot::ofNode(cond.node));
            ast_->set(id, 1, Slot::ofList(thenList));
            ast_->set(id, 2, eif == UINT32_MAX ? Slot::null() : Slot::ofList(eif));
            ast_->set(id, 3, els);
            return {id};
        }
        case NodeKind::WhileStatement: {
            ExprResult cond = rwExpr(st.f[0].idx, scope);
            const uint32_t body =
                rwBlock(st.f[1].tag == Slot::Tag::List ? st.f[1].idx : UINT32_MAX, scope);
            const uint32_t id = ast_->add(NodeKind::WhileStatement, 0);
            ast_->set(id, 0, Slot::ofNode(cond.node));
            ast_->set(id, 1, Slot::ofList(body));
            return {id};
        }
        case NodeKind::ForStatement:
            return rwFor(stmtId, scope);
        case NodeKind::ReturnStatement: {
            if (st.f[0].tag != Slot::Tag::Node) return {stmtId};
            ExprResult val = rwExpr(st.f[0].idx, scope);
            const uint32_t id = ast_->add(NodeKind::ReturnStatement, 0);
            ast_->set(id, 0, Slot::ofNode(val.node));
            return {id};
        }
        case NodeKind::TypedFuncDeclaration: {
            Scope fscope;
            if (st.f[3].tag == Slot::Tag::List) {
                for (const Slot& p : ast_->listAt(st.f[3].idx)) {
                    if (p.tag == Slot::Tag::Str) fscope[ast_->strAt(p.idx)] = "";
                }
            }
            const uint32_t body =
                rwBlock(st.f[5].tag == Slot::Tag::List ? st.f[5].idx : UINT32_MAX, &fscope);
            const uint32_t id = ast_->add(NodeKind::TypedFuncDeclaration, 0);
            for (int k = 0; k < 5; k++) ast_->set(id, k, st.f[k]);
            ast_->set(id, 5, Slot::ofList(body));
            return {id};
        }
        case NodeKind::FuncDeclaration: {
            Scope fscope;
            if (st.f[2].tag == Slot::Tag::List) {
                for (const Slot& p : ast_->listAt(st.f[2].idx)) {
                    if (p.tag == Slot::Tag::Str) fscope[ast_->strAt(p.idx)] = "";
                }
            }
            const uint32_t body =
                rwBlock(st.f[3].tag == Slot::Tag::List ? st.f[3].idx : UINT32_MAX, &fscope);
            const uint32_t id = ast_->add(NodeKind::FuncDeclaration, 0);
            ast_->set(id, 0, st.f[0]);
            ast_->set(id, 1, st.f[1]);
            ast_->set(id, 2, st.f[2]);
            ast_->set(id, 3, Slot::ofList(body));
            return {id};
        }
        case NodeKind::ClassDeclaration: {
            const std::string cname = ast_->strAt(st.f[0].idx);
            std::vector<Slot> members;
            if (st.f[1].tag == Slot::Tag::List) {
                for (const Slot& ms : ast_->listAt(st.f[1].idx)) {
                    if (ms.tag != Slot::Tag::Node) continue;
                    const Node m = ast_->nodeAt(ms.idx);
                    if (m.kind == NodeKind::Method) {
                        Scope mscope;
                        mscope["this"] = cname;
                        if (m.f[2].tag == Slot::Tag::List) {
                            for (const Slot& p : ast_->listAt(m.f[2].idx)) {
                                if (p.tag == Slot::Tag::Str) mscope[ast_->strAt(p.idx)] = "";
                            }
                        }
                        const uint32_t mbody =
                            rwBlock(m.f[3].tag == Slot::Tag::List ? m.f[3].idx : UINT32_MAX,
                                    &mscope);
                        const uint32_t mid = ast_->add(NodeKind::Method, 0);
                        ast_->set(mid, 0, m.f[0]);
                        ast_->set(mid, 1, m.f[1]);
                        ast_->set(mid, 2, m.f[2]);
                        ast_->set(mid, 3, Slot::ofList(mbody));
                        members.push_back(Slot::ofNode(mid));
                    } else {
                        members.push_back(ms);
                    }
                }
            }
            const uint32_t id = ast_->add(NodeKind::ClassDeclaration, 0);
            ast_->set(id, 0, st.f[0]);
            ast_->set(id, 1, Slot::ofList(ast_->list(std::move(members))));
            return {id};
        }
        case NodeKind::ThrowStatement: {
            ExprResult val = rwExpr(st.f[0].idx, scope);
            const uint32_t id = ast_->add(NodeKind::ThrowStatement, 0);
            ast_->set(id, 0, Slot::ofNode(val.node));
            return {id};
        }
        case NodeKind::TryStatement: {
            const uint32_t body =
                rwBlock(st.f[0].tag == Slot::Tag::List ? st.f[0].idx : UINT32_MAX, scope);
            const uint32_t cbody =
                rwBlock(st.f[2].tag == Slot::Tag::List ? st.f[2].idx : UINT32_MAX, scope);
            if (st.f[1].tag == Slot::Tag::Str) (*scope)[ast_->strAt(st.f[1].idx)] = "";
            const uint32_t id = ast_->add(NodeKind::TryStatement, 0);
            ast_->set(id, 0, Slot::ofList(body));
            ast_->set(id, 1, st.f[1]);
            ast_->set(id, 2, Slot::ofList(cbody));
            return {id};
        }
        case NodeKind::FieldAssignment: {
            ExprResult obj = rwExpr(st.f[0].idx, scope);
            ExprResult val = rwExpr(st.f[2].idx, scope);
            if (!obj.type.empty() && st.f[0].tag == Slot::Tag::Node) {
                const Node on = ast_->nodeAt(st.f[0].idx);
                if (on.kind == NodeKind::Identifier && ast_->strAt(on.f[0].idx) == "this" &&
                    !val.type.empty()) {
                    auto it = classes_.find(obj.type);
                    if (it != classes_.end()) {
                        it->second.fieldTypes[ast_->strAt(st.f[1].idx)] = val.type;
                    }
                }
            }
            const uint32_t id = ast_->add(NodeKind::FieldAssignment, 0);
            ast_->set(id, 0, Slot::ofNode(obj.node));
            ast_->set(id, 1, st.f[1]);
            ast_->set(id, 2, Slot::ofNode(val.node));
            return {id};
        }
        default:
            return {stmtId};
    }
}

// ---------------------------------------------------------------- 表达式改写
std::vector<uint32_t> ProtoBinder::rwExprList(uint32_t listId, Scope* scope) {
    std::vector<uint32_t> out;
    for (const Slot& a : ast_->listAt(listId)) {
        if (a.tag != Slot::Tag::Node) continue;
        out.push_back(rwExpr(a.idx, scope).node);
    }
    return out;
}

ProtoBinder::ExprResult ProtoBinder::rwBinary(uint32_t exprId, Scope* scope) {
    const Node e = ast_->nodeAt(exprId);
    const std::string op = ast_->strAt(e.f[0].idx);
    ExprResult ln = rwExpr(e.f[1].idx, scope);
    ExprResult rn = rwExpr(e.f[2].idx, scope);
    auto it = classes_.find(ln.type);
    const char* dunder = arithDunderFor(op);
    if (!ln.type.empty() && it != classes_.end() && dunder &&
        it->second.has(dunder)) {
        const uint32_t call = mcall(ln.node, dunder, {Slot::ofNode(rn.node)});
        return {call, op == "==" ? std::string() : ln.type};
    }
    if (op == "+") {
        if (!ln.type.empty() && it != classes_.end() && it->second.has("__to_str")) {
            const uint32_t left2 = mcall(ln.node, "__to_str", {});
            const uint32_t id = ast_->add(NodeKind::BinaryOp, 0);
            ast_->set(id, 0, e.f[0]);
            ast_->set(id, 1, Slot::ofNode(left2));
            ast_->set(id, 2, Slot::ofNode(rn.node));
            return {id, ""};
        }
        auto rit = classes_.find(rn.type);
        if (!rn.type.empty() && rit != classes_.end() && rit->second.has("__to_str")) {
            const uint32_t right2 = mcall(rn.node, "__to_str", {});
            const uint32_t id = ast_->add(NodeKind::BinaryOp, 0);
            ast_->set(id, 0, e.f[0]);
            ast_->set(id, 1, Slot::ofNode(ln.node));
            ast_->set(id, 2, Slot::ofNode(right2));
            return {id, ""};
        }
    }
    if (ln.node != e.f[1].idx || rn.node != e.f[2].idx) {
        const uint32_t id = ast_->add(NodeKind::BinaryOp, 0);
        ast_->set(id, 0, e.f[0]);
        ast_->set(id, 1, Slot::ofNode(ln.node));
        ast_->set(id, 2, Slot::ofNode(rn.node));
        return {id, ""};
    }
    return {exprId, ""};
}

ProtoBinder::ExprResult ProtoBinder::rwExpr(uint32_t exprId, Scope* scope) {
    const Node e = ast_->nodeAt(exprId);
    switch (e.kind) {
        case NodeKind::Literal:
            return {exprId, ""};
        case NodeKind::Identifier: {
            const std::string name = ast_->strAt(e.f[0].idx);
            auto it = scope->find(name);
            return {exprId, it != scope->end() ? it->second : std::string()};
        }
        case NodeKind::Parenthesized:
            return e.f[0].tag == Slot::Tag::Node ? rwExpr(e.f[0].idx, scope)
                                                 : ExprResult{exprId, ""};
        case NodeKind::FunctionCall: {
            std::vector<uint32_t> args;
            std::vector<std::string> types;
            bool changed = false;
            if (e.f[1].tag == Slot::Tag::List) {
                for (const Slot& a : ast_->listAt(e.f[1].idx)) {
                    if (a.tag != Slot::Tag::Node) continue;
                    ExprResult na = rwExpr(a.idx, scope);
                    if (na.node != a.idx) changed = true;
                    args.push_back(na.node);
                    types.push_back(na.type);
                }
            }
            const std::string fname = ast_->strAt(e.f[0].idx);
            const std::string t = classes_.count(fname) ? fname : std::string();
            if (fname == "output") {
                for (size_t i = 0; i < args.size(); i++) {
                    auto it = classes_.find(types[i]);
                    if (!types[i].empty() && it != classes_.end() &&
                        it->second.has("__to_str")) {
                        args[i] = mcall(args[i], "__to_str", {});
                        changed = true;
                    }
                }
            }
            if (!changed) return {exprId, t};
            std::vector<Slot> argSlots;
            for (uint32_t id : args) argSlots.push_back(Slot::ofNode(id));
            const uint32_t id = ast_->add(NodeKind::FunctionCall, 0);
            ast_->set(id, 0, e.f[0]);
            ast_->set(id, 1, e.f[1].tag == Slot::Tag::List ? Slot::ofList(ast_->list(argSlots))
                                                           : Slot::null());
            return {id, t};
        }
        case NodeKind::MethodCall: {
            ExprResult recv = rwExpr(e.f[0].idx, scope);
            std::vector<uint32_t> args;
            if (e.f[2].tag == Slot::Tag::List) {
                for (const Slot& a : ast_->listAt(e.f[2].idx)) {
                    if (a.tag == Slot::Tag::Node) args.push_back(rwExpr(a.idx, scope).node);
                }
            }
            const std::string mname = ast_->strAt(e.f[1].idx);
            std::string t;
            auto it = classes_.find(recv.type);
            if (!recv.type.empty() && it != classes_.end() && isSameTypeDunder(mname) &&
                it->second.has(mname)) {
                t = recv.type;
            }
            std::vector<Slot> argSlots;
            for (uint32_t id : args) argSlots.push_back(Slot::ofNode(id));
            const uint32_t id = ast_->add(NodeKind::MethodCall, 0);
            ast_->set(id, 0, Slot::ofNode(recv.node));
            ast_->set(id, 1, e.f[1]);
            ast_->set(id, 2, e.f[2].tag == Slot::Tag::List ? Slot::ofList(ast_->list(argSlots))
                                                           : Slot::null());
            return {id, t};
        }
        case NodeKind::FieldAccess: {
            ExprResult obj = rwExpr(e.f[0].idx, scope);
            std::string t;
            auto it = classes_.find(obj.type);
            if (!obj.type.empty() && it != classes_.end()) {
                auto ft = it->second.fieldTypes.find(ast_->strAt(e.f[1].idx));
                if (ft != it->second.fieldTypes.end()) t = ft->second;
            }
            const uint32_t id = ast_->add(NodeKind::FieldAccess, 0);
            ast_->set(id, 0, Slot::ofNode(obj.node));
            ast_->set(id, 1, e.f[1]);
            return {id, t};
        }
        case NodeKind::FieldAssignment: {
            ExprResult obj = rwExpr(e.f[0].idx, scope);
            ExprResult val = rwExpr(e.f[2].idx, scope);
            if (!obj.type.empty() && e.f[0].tag == Slot::Tag::Node) {
                const Node on = ast_->nodeAt(e.f[0].idx);
                if (on.kind == NodeKind::Identifier && ast_->strAt(on.f[0].idx) == "this" &&
                    !val.type.empty()) {
                    auto it = classes_.find(obj.type);
                    if (it != classes_.end()) {
                        it->second.fieldTypes[ast_->strAt(e.f[1].idx)] = val.type;
                    }
                }
            }
            const uint32_t id = ast_->add(NodeKind::FieldAssignment, 0);
            ast_->set(id, 0, Slot::ofNode(obj.node));
            ast_->set(id, 1, e.f[1]);
            ast_->set(id, 2, Slot::ofNode(val.node));
            return {id, ""};
        }
        case NodeKind::BinaryOp:
            return rwBinary(exprId, scope);
        case NodeKind::UnaryOp: {
            ExprResult inner = rwExpr(e.f[1].idx, scope);
            const uint32_t id = ast_->add(NodeKind::UnaryOp, 0);
            ast_->set(id, 0, e.f[0]);
            ast_->set(id, 1, Slot::ofNode(inner.node));
            return {id, ""};
        }
        case NodeKind::TernaryExpr: {
            ExprResult c = rwExpr(e.f[0].idx, scope);
            ExprResult a = rwExpr(e.f[1].idx, scope);
            ExprResult b = rwExpr(e.f[2].idx, scope);
            const uint32_t id = ast_->add(NodeKind::TernaryExpr, 0);
            ast_->set(id, 0, Slot::ofNode(c.node));
            ast_->set(id, 1, Slot::ofNode(a.node));
            ast_->set(id, 2, Slot::ofNode(b.node));
            return {id, a.type == b.type ? a.type : std::string()};
        }
        case NodeKind::Array: {
            uint32_t elems = UINT32_MAX;
            if (e.f[0].tag == Slot::Tag::List) {
                std::vector<Slot> v;
                for (uint32_t id : rwExprList(e.f[0].idx, scope))
                    v.push_back(Slot::ofNode(id));
                elems = ast_->list(std::move(v));
            }
            const uint32_t id = ast_->add(NodeKind::Array, 0);
            ast_->set(id, 0, elems == UINT32_MAX ? Slot::null() : Slot::ofList(elems));
            return {id, ""};
        }
        case NodeKind::Dict: {
            std::vector<Slot> entries;
            bool changed = false;
            if (e.f[0].tag == Slot::Tag::List) {
                for (const Slot& es : ast_->listAt(e.f[0].idx)) {
                    if (es.tag != Slot::Tag::Node) continue;
                    const Node en = ast_->nodeAt(es.idx);
                    ExprResult nk = rwExpr(en.f[0].idx, scope);
                    ExprResult nv = rwExpr(en.f[1].idx, scope);
                    if (nk.node != en.f[0].idx || nv.node != en.f[1].idx) changed = true;
                    const uint32_t eid = ast_->add(NodeKind::DictEntry, 0);
                    ast_->set(eid, 0, Slot::ofNode(nk.node));
                    ast_->set(eid, 1, Slot::ofNode(nv.node));
                    entries.push_back(Slot::ofNode(eid));
                }
            }
            if (!changed) return {exprId, ""};
            const uint32_t id = ast_->add(NodeKind::Dict, 0);
            ast_->set(id, 0, Slot::ofList(ast_->list(std::move(entries))));
            return {id, ""};
        }
        case NodeKind::ArrayIndex: {
            const std::string name = ast_->strAt(e.f[0].idx);
            ExprResult idx = rwExpr(e.f[1].idx, scope);
            auto scopeIt = scope->find(name);
            const std::string cls =
                scopeIt != scope->end() ? scopeIt->second : std::string();
            auto it = classes_.find(cls);
            if (!cls.empty() && it != classes_.end() && it->second.has("__index_get")) {
                const uint32_t recv = ast_->add(NodeKind::Identifier, 0);
                ast_->set(recv, 0, strSlot(ast_, name));
                return {mcall(recv, "__index_get", {Slot::ofNode(idx.node)}), ""};
            }
            const uint32_t id = ast_->add(NodeKind::ArrayIndex, 0);
            ast_->set(id, 0, e.f[0]);
            ast_->set(id, 1, Slot::ofNode(idx.node));
            return {id, ""};
        }
        case NodeKind::ArrayIndexChain: {
            ExprResult base = rwExpr(e.f[0].idx, scope);
            ExprResult idx = rwExpr(e.f[1].idx, scope);
            auto it = classes_.find(base.type);
            if (!base.type.empty() && it != classes_.end() &&
                it->second.has("__index_get")) {
                return {mcall(base.node, "__index_get", {Slot::ofNode(idx.node)}), ""};
            }
            const uint32_t id = ast_->add(NodeKind::ArrayIndexChain, 0);
            ast_->set(id, 0, Slot::ofNode(base.node));
            ast_->set(id, 1, Slot::ofNode(idx.node));
            return {id, ""};
        }
        case NodeKind::LambdaExpr:
        case NodeKind::TryStatement:
        case NodeKind::ThrowStatement:
            return {exprId, ""};
        default:
            return {exprId, ""};
    }
}

uint32_t ProtoBinder::bind(uint32_t root) {
    collectClasses(root);
    if (classes_.empty() || !anyDunder()) return root;
    const Node rn = ast_->nodeAt(root);
    if (rn.kind != NodeKind::Start || rn.f[0].tag != Slot::Tag::List) return root;

    for (const Slot& s : ast_->listAt(rn.f[0].idx)) {
        if (s.tag != Slot::Tag::Node) continue;
        const Node st = ast_->nodeAt(s.idx);
        if (st.kind != NodeKind::ClassDeclaration) continue;
        collectFieldInits(ast_->strAt(st.f[0].idx),
                          st.f[1].tag == Slot::Tag::List ? st.f[1].idx : UINT32_MAX);
    }
    for (const Slot& s : ast_->listAt(rn.f[0].idx)) {
        if (s.tag != Slot::Tag::Node) continue;
        const Node st = ast_->nodeAt(s.idx);
        if (st.kind != NodeKind::ClassDeclaration) continue;
        scanMethodFieldWrites(ast_->strAt(st.f[0].idx),
                              st.f[1].tag == Slot::Tag::List ? st.f[1].idx : UINT32_MAX);
    }

    Scope scope;
    std::vector<Slot> out;
    for (const Slot& s : ast_->listAt(rn.f[0].idx)) {
        if (s.tag != Slot::Tag::Node) continue;
        std::vector<uint32_t> got = rwStmt(s.idx, &scope);
        for (uint32_t id : got) out.push_back(Slot::ofNode(id));
    }
    const uint32_t newList = ast_->list(std::move(out));
    const uint32_t newRoot = ast_->add(NodeKind::Start, 0);
    ast_->set(newRoot, 0, Slot::ofList(newList));
    return newRoot;
}

}  // namespace qotc
