#include "qotc/bytecode.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <optional>
#include <stdexcept>

#include "qotc/builtins.h"
#include "qotc/common.h"

namespace qotc {

namespace {

bool startsWith(const std::string& s, const char* p) {
    const size_t n = std::strlen(p);
    return s.size() >= n && s.compare(0, n, p) == 0;
}

std::vector<std::string> sortedSet(const std::unordered_set<std::string>& s) {
    std::vector<std::string> out(s.begin(), s.end());
    std::sort(out.begin(), out.end());
    return out;
}

VmInstr noArg(uint8_t op) {
    VmInstr i;
    i.op = op;
    return i;
}

}  // namespace

// ---------------------------------------------------------------- VmCode
int VmCode::internVar(const std::string& name) {
    auto it = varIndex.find(name);
    if (it != varIndex.end()) return it->second;
    const int idx = (int)varNames.size();
    varNames.push_back(name);
    varIndex[name] = idx;
    return idx;
}

int VmCode::internFunc(const std::string& name) {
    auto it = funcIndex.find(name);
    if (it != funcIndex.end()) return it->second;
    const int idx = (int)funcNames.size();
    funcNames.push_back(name);
    funcIndex[name] = idx;
    return idx;
}

int VmCode::internConst(const VmConst& c) {
    std::string key;
    switch (c.kind) {
        case VmConst::Kind::None:
            key = "n";
            break;
        case VmConst::Kind::Bool:
            key = c.b ? "b1" : "b0";
            break;
        case VmConst::Kind::Int:
            key = "i" + std::to_string(c.i);
            break;
        case VmConst::Kind::Double: {
            uint64_t bits = 0;
            std::memcpy(&bits, &c.d, 8);
            key = "f" + std::to_string(bits);
            break;
        }
        case VmConst::Kind::String:
            key = "s" + c.s;
            break;
        case VmConst::Kind::Bytes:
            key = "y" + c.s;
            break;
        case VmConst::Kind::Code:
            return addCodeConst(c.code);
    }
    auto it = constIndex.find(key);
    if (it != constIndex.end()) return it->second;
    const int idx = (int)constants.size();
    constants.push_back(c);
    constIndex[key] = idx;
    return idx;
}

int VmCode::addCodeConst(std::shared_ptr<VmCode> code) {
    const int idx = (int)constants.size();
    VmConst c;
    c.kind = VmConst::Kind::Code;
    c.code = std::move(code);
    constants.push_back(std::move(c));
    return idx;
}

// ---------------------------------------------------------------- 编译器
uint32_t BytecodeCompiler::mk(NodeKind k, std::initializer_list<Slot> fields) {
    const uint32_t id = ast_->add(k, 0);
    int i = 0;
    for (const Slot& s : fields) {
        if (i >= 6) break;
        ast_->set(id, i++, s);
    }
    return id;
}

Slot BytecodeCompiler::strSlot(const std::string& s) { return Slot::ofStr(ast_->intern(s)); }

Slot BytecodeCompiler::idSlot(const std::string& name) {
    return Slot::ofNode(mk(NodeKind::Identifier, {strSlot(name)}));
}

Slot BytecodeCompiler::argsSlot(std::initializer_list<Slot> items) {
    std::vector<Slot> v(items);
    return Slot::ofList(ast_->list(std::move(v)));
}

int BytecodeCompiler::internGlobal(const std::string& name) {
    auto it = globalIndex_.find(name);
    if (it != globalIndex_.end()) return it->second;
    const int idx = (int)globalNames_.size();
    globalNames_.push_back(name);
    globalIndex_[name] = idx;
    return idx;
}

int BytecodeCompiler::objFieldId(const std::string& name) {
    auto it = objFieldIds_.find(name);
    if (it != objFieldIds_.end()) return it->second;
    const int fid = (int)objFieldIds_.size();
    objFieldIds_[name] = fid;
    objFieldOrder_.push_back(name);
    return fid;
}

int BytecodeCompiler::objMethodId(const std::string& name) {
    auto it = objMethodIds_.find(name);
    if (it != objMethodIds_.end()) return it->second;
    const int mid = (int)objMethodIds_.size();
    objMethodIds_[name] = mid;
    objMethodOrder_.push_back(name);
    return mid;
}

bool BytecodeCompiler::rangeIsStaticallyNumeric(const Slot& s) const {
    if (s.tag != Slot::Tag::Node) return false;
    const Node n = ast_->nodeAt(s.idx);
    switch (n.kind) {
        case NodeKind::Literal:
            // Python: isinstance(expr[1], (int, float)) —— bool 是 int 子类，
            // 所以 true/false 也算「静态数字」（走单循环，不是双分支）。
            return n.f[0].tag == Slot::Tag::Int || n.f[0].tag == Slot::Tag::BigInt ||
                   n.f[0].tag == Slot::Tag::Float || n.f[0].tag == Slot::Tag::Bool;
        case NodeKind::Parenthesized:
            return rangeIsStaticallyNumeric(n.f[0]);
        case NodeKind::UnaryOp: {
            const std::string op = ast_->strAt(n.f[0].idx);
            if (op != "UMINUS") return false;
            return rangeIsStaticallyNumeric(n.f[1]);
        }
        case NodeKind::BinaryOp: {
            const std::string op = ast_->strAt(n.f[0].idx);
            if (op != "+" && op != "-" && op != "*" && op != "/" && op != "%" && op != "^")
                return false;
            return rangeIsStaticallyNumeric(n.f[1]) && rangeIsStaticallyNumeric(n.f[2]);
        }
        default:
            return false;
    }
}

double BytecodeCompiler::forStepValue(const Slot& stepExpr, Ast* ast) {
    // 与 grammar.statically_numeric_value 同口径（sema 已立法，这里防御复算）。
    std::function<std::optional<double>(const Slot&)> ev =
        [&](const Slot& s) -> std::optional<double> {
        if (s.tag != Slot::Tag::Node) return std::nullopt;
        const Node n = ast->nodeAt(s.idx);
        if (n.kind == NodeKind::Literal) {
            const Slot& v = n.f[0];
            if (v.tag == Slot::Tag::Int) return (double)v.ival;
            if (v.tag == Slot::Tag::BigInt) return std::strtod(ast->strAt(v.idx).c_str(), nullptr);
            if (v.tag == Slot::Tag::Float) return v.fval;
            return std::nullopt;
        }
        if (n.kind == NodeKind::Parenthesized) return ev(n.f[0]);
        if (n.kind == NodeKind::UnaryOp) {
            const std::string op = ast->strAt(n.f[0].idx);
            if (op != "UMINUS") return std::nullopt;
            auto v = ev(n.f[1]);
            if (!v) return std::nullopt;
            return -*v;
        }
        if (n.kind == NodeKind::BinaryOp) {
            const std::string op = ast->strAt(n.f[0].idx);
            if (op != "+" && op != "-" && op != "*" && op != "/" && op != "%" && op != "^")
                return std::nullopt;
            auto a = ev(n.f[1]);
            auto b = ev(n.f[2]);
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
    };
    auto v = ev(stepExpr);
    if (!v || *v == 0.0) {
        throw CompileError(Diag{4005, Level::Error, "for 的 by 步长必须是编译期非零数字", "", 0, 0, ""});
    }
    return *v;
}

int BytecodeCompiler::varOperand(VmCode* code, const std::string& name, bool declaring) {
    if (!frames_.empty()) {
        Frame& fr = frames_.back();
        if (fr.captured.count(name)) {
            auto it = fr.envIdx.find(name);
            int idx;
            if (it == fr.envIdx.end()) {
                idx = (int)fr.envIdx.size();
                fr.envIdx[name] = idx;
            } else {
                idx = it->second;
            }
            return (int)(VM_UPVAL_BIT | ((0u & 0x1FFu) << 20) | ((uint32_t)idx & 0xFFFFFu));
        }
        for (int lvl = 2; lvl <= (int)frames_.size(); lvl++) {
            Frame& anc = frames_[frames_.size() - (size_t)lvl];
            if (anc.captured.count(name) || anc.declared.count(name)) {
                auto it = anc.envIdx.find(name);
                int idx;
                if (it == anc.envIdx.end()) {
                    idx = (int)anc.envIdx.size();
                    anc.envIdx[name] = idx;
                } else {
                    idx = it->second;
                }
                return (int)(VM_UPVAL_BIT | (((uint32_t)(lvl - 1) & 0x1FFu) << 20) |
                             ((uint32_t)idx & 0xFFFFFu));
            }
        }
    }
    if (code->isFunction) {
        if (declaring || startsWith(name, "__")) code->localNames.insert(name);
        if (code->localNames.count(name)) return code->internVar(name);
    }
    return (int)(VM_GLOBAL_BIT | (uint32_t)internGlobal(name));
}

// ---------------------------------------------------------------- 【F-FINALLY】
int BytecodeCompiler::emitTryPush(VmCode* code) {
    const int pos = (int)code->instructions.size();
    VmInstr tp;
    tp.op = VM_TRY_PUSH;
    tp.kind = VmInstr::ArgKind::Int;
    tp.i1 = 0;
    code->instructions.push_back(tp);
    tryDepth_++;
    return pos;
}

void BytecodeCompiler::emitTryPop(VmCode* code) {
    VmInstr pop;
    pop.op = VM_TRY_POP;
    pop.kind = VmInstr::ArgKind::None;
    code->instructions.push_back(pop);
    if (tryDepth_ > 0) tryDepth_--;
}

int BytecodeCompiler::emitJumpPlaceholder(VmCode* code, uint8_t op) {
    const int pos = (int)code->instructions.size();
    VmInstr j;
    j.op = op;
    j.kind = VmInstr::ArgKind::Int;
    j.i1 = 0;
    code->instructions.push_back(j);
    return pos;
}

// 在「提前退出」点（return / stop / continue）展开 mark 之后的全部 finally：
// 由内向外逐个**内联展开**它的体。关键在于**非破坏性视图** ——
//   * 全局 finallyStack_ 只在编译某个体期间被截短到该层之外（体内再出现
//     return/stop 时只会展开更外层的，语义正确），编译完立刻恢复；
//   * 不发射 TRY_POP：native/C 后端的着陆链在 RET/JMP 处由
//     restoreLandings/needUnwindJump 统一摘除，而**线性指令流里每个
//     TRY_PUSH 必须恰好有一个 TRY_POP** —— 多发射一个就会把后端的编译期
//     配对栈打乱（TRY_POP 无配对 / 摘错着陆点）。同一个 try 体内有多条
//     提前退出路径，所以这条约束是硬的。
void BytecodeCompiler::emitFinallyForExit(VmCode* code, size_t mark) {
    const size_t total = finallyStack_.size();
    for (size_t k = total; k > mark; k--) {
        const PendingFinally pf = finallyStack_[k - 1];
        const std::vector<PendingFinally> saved = finallyStack_;
        finallyStack_.resize(k - 1);
        // 重入守卫：内联执行的这段 finally 期间，若它自己抛异常，本 try 的
        // 着陆点会看到 @run=true 并**直接外抛**（而不是再跑一遍 finally）。
        if (!pf.runName.empty()) emitBoolAssign(code, pf.runName, true);
        if (pf.bodyList != UINT32_MAX) compileList(pf.bodyList, code);
        if (!pf.runName.empty()) emitBoolAssign(code, pf.runName, false);
        finallyStack_ = saved;
    }
}

void BytecodeCompiler::emitBoolAssign(VmCode* code, const std::string& name, bool v) {
    const uint32_t lit = mk(NodeKind::Literal, {Slot::ofBool(v)});
    compileNode(mk(NodeKind::Assignment, {strSlot(name), Slot::ofNode(lit)}), code);
}

void BytecodeCompiler::compileTryFinally(uint32_t nodeId, VmCode* code) {
    const Node n = ast_->nodeAt(nodeId);
    finCounter_++;
    const std::string thrName = "@fin_thr_" + std::to_string(finCounter_);
    const std::string valName = "@fin_val_" + std::to_string(finCounter_);
    const std::string runName = "@fin_run_" + std::to_string(finCounter_);
    const bool hasCatch = (n.f[2].tag == Slot::Tag::List);
    const uint32_t bodyList = n.f[0].tag == Slot::Tag::List ? n.f[0].idx : UINT32_MAX;
    const uint32_t catchBody = n.f[2].tag == Slot::Tag::List ? n.f[2].idx : UINT32_MAX;
    const uint32_t finBody = n.f[3].tag == Slot::Tag::List ? n.f[3].idx : UINT32_MAX;

    // 三个隐藏槽：
    //   @thr  待传播异常（finally 跑完后决定是否重抛）
    //   @val  待传播异常值
    //   @run  finally 体正在执行 —— 提前退出路径上 finally 里抛出的异常
    //         必须**直接外抛**，不能被本 try 的着陆点再次接住（否则
    //         「return → 跑 finally → finally 抛 → 又回到 finally」会死循环）。
    auto declBool = [&](const std::string& name, bool v) {
        const uint32_t lit = mk(NodeKind::Literal, {Slot::ofBool(v)});
        compileNode(mk(NodeKind::VarDeclaration, {strSlot(name), Slot::ofNode(lit)}), code);
    };
    auto assignBool = [&](const std::string& name, bool v) {
        const uint32_t lit = mk(NodeKind::Literal, {Slot::ofBool(v)});
        compileNode(mk(NodeKind::Assignment, {strSlot(name), Slot::ofNode(lit)}), code);
    };
    declBool(thrName, false);
    {
        const uint32_t lit = mk(NodeKind::Literal, {Slot::null()});
        compileNode(mk(NodeKind::VarDeclaration, {strSlot(valName), Slot::ofNode(lit)}),
                    code);
    }
    declBool(runName, false);

    PendingFinally pf;
    pf.bodyList = finBody;
    pf.tryDepth = tryDepth_;
    pf.runName = runName;
    const size_t finMark = finallyStack_.size();
    finallyStack_.push_back(pf);

    const int pushPos = emitTryPush(code);
    if (bodyList != UINT32_MAX) compileList(bodyList, code);
    emitTryPop(code);
    const int jmpNorm = emitJumpPlaceholder(code);

    // ---- 着陆点：有 catch 时是 catch 入口，否则直接是 EXC ----
    const int landing = (int)code->instructions.size();
    code->instructions[pushPos].i1 = landing;
    int excPos = landing;
    int jmpCatch = -1;
    if (hasCatch) {
        if (n.f[1].tag == Slot::Tag::Str) {
            const std::string catchVar = ast_->strAt(n.f[1].idx);
            const int varIdx = varOperand(code, catchVar, true);
            VmInstr cb;
            cb.op = VM_CATCH_BIND;
            cb.kind = VmInstr::ArgKind::Int;
            cb.i1 = varIdx;
            code->instructions.push_back(cb);
        }
        const int push2 = emitTryPush(code);
        if (catchBody != UINT32_MAX) compileList(catchBody, code);
        emitTryPop(code);
        jmpCatch = emitJumpPlaceholder(code);
        excPos = (int)code->instructions.size();
        code->instructions[push2].i1 = excPos;
    }

    // ---- EXC：绑定待传播异常、置标志；若 finally 已在内联执行（提前退出
    //      路径上抛出），直接外抛，绝不二次进入 finally ----
    {
        const int varIdx = varOperand(code, valName);
        VmInstr cb;
        cb.op = VM_CATCH_BIND;
        cb.kind = VmInstr::ArgKind::Int;
        cb.i1 = varIdx;
        code->instructions.push_back(cb);
        assignBool(thrName, true);
        compileNode(mk(NodeKind::Identifier, {strSlot(runName)}), code);
        const int jRun = emitJumpPlaceholder(code, VM_JUMP_IF_FALSE);
        compileNode(mk(NodeKind::Identifier, {strSlot(valName)}), code);
        code->instructions.push_back(noArg(VM_THROW));
        code->instructions[jRun].i1 = (int)code->instructions.size();
    }
    const int jmpExc = emitJumpPlaceholder(code);

    // ---- FIN：finally 体（**唯一一份**）+ 条件重抛 ----
    const int finPos = (int)code->instructions.size();
    code->instructions[jmpNorm].i1 = finPos;
    if (jmpCatch >= 0) code->instructions[jmpCatch].i1 = finPos;
    code->instructions[jmpExc].i1 = finPos;

    finallyStack_.resize(finMark);  // 自身出栈：体内的 return 不再重跑自己
    tryDepth_ = pf.tryDepth;        // 异常帧已被摘除（编译器侧对齐）
    assignBool(runName, true);
    if (finBody != UINT32_MAX) compileList(finBody, code);
    assignBool(runName, false);

    compileNode(mk(NodeKind::Identifier, {strSlot(thrName)}), code);
    const int jf = emitJumpPlaceholder(code, VM_JUMP_IF_FALSE);
    compileNode(mk(NodeKind::Identifier, {strSlot(valName)}), code);
    code->instructions.push_back(noArg(VM_THROW));
    code->instructions[jf].i1 = (int)code->instructions.size();
}

// ---------------------------------------------------------------- 捕获分析
void BytecodeCompiler::scanScope(uint32_t nodeId, std::unordered_set<std::string>* declared,
                                 std::unordered_set<std::string>* used,
                                 std::vector<uint32_t>* nested) {
    const Node n = ast_->nodeAt(nodeId);
    if (n.kind == NodeKind::FuncDeclaration) {
        nested->push_back(nodeId);
        declared->insert(ast_->strAt(n.f[1].idx));
        return;
    }
    if (n.kind == NodeKind::LambdaExpr) {
        nested->push_back(nodeId);
        return;
    }
    if (n.kind == NodeKind::Identifier) {
        used->insert(ast_->strAt(n.f[0].idx));
        return;
    }
    if (n.kind == NodeKind::VarDeclaration || n.kind == NodeKind::ConstDeclaration ||
        n.kind == NodeKind::ArrayDeclaration || n.kind == NodeKind::DictDeclaration) {
        declared->insert(ast_->strAt(n.f[0].idx));
    } else if (n.kind == NodeKind::Assignment) {
        used->insert(ast_->strAt(n.f[0].idx));
    } else if (n.kind == NodeKind::FunctionCall) {
        used->insert(ast_->strAt(n.f[0].idx));
    } else if (n.kind == NodeKind::FunctionRef) {
        used->insert(ast_->strAt(n.f[0].idx));
    } else if (n.kind == NodeKind::ForStatement) {
        declared->insert(ast_->strAt(n.f[0].idx));
    } else if (n.kind == NodeKind::TryStatement) {
        if (n.f[1].tag == Slot::Tag::Str) declared->insert(ast_->strAt(n.f[1].idx));
    }
    for (uint32_t i = 0; i < n.nfields; i++) {
        scanScopeSlot(n.f[i], declared, used, nested);
    }
}

// Python 的 _scan_scope 对 list 递归（astcomopt 折叠后的嵌套块）。None 与
// 其它标量直接返回；这里照抄该递归面。
void BytecodeCompiler::scanScopeSlot(const Slot& s,
                                     std::unordered_set<std::string>* declared,
                                     std::unordered_set<std::string>* used,
                                     std::vector<uint32_t>* nested) {
    if (s.tag == Slot::Tag::Null) return;
    if (s.tag == Slot::Tag::List) {
        const std::vector<Slot> items = ast_->listAt(s.idx);
        for (const Slot& c : items) scanScopeSlot(c, declared, used, nested);
        return;
    }
    if (s.tag != Slot::Tag::Node) return;
    scanScope(s.idx, declared, used, nested);
}

void BytecodeCompiler::visitFuncNode(uint32_t nodeId, bool isLambda, bool isNested,
                                     std::unordered_set<std::string>* escapedOut) {
    const Node n = ast_->nodeAt(nodeId);
    std::unordered_set<std::string> declared;
    std::unordered_set<std::string> used;
    std::vector<uint32_t> nested;
    uint32_t paramsList = 0;
    uint32_t bodyNode = 0;
    if (isLambda) {
        if (n.f[0].tag == Slot::Tag::List) {
            for (const Slot& p : ast_->listAt(n.f[0].idx)) {
                if (p.tag == Slot::Tag::Str) declared.insert(ast_->strAt(p.idx));
            }
        }
        bodyNode = n.f[1].idx;
        (void)paramsList;
        if (n.f[1].tag == Slot::Tag::Node) scanScope(bodyNode, &declared, &used, &nested);
    } else {
        if (n.f[2].tag == Slot::Tag::List) {
            for (const Slot& p : ast_->listAt(n.f[2].idx)) {
                if (p.tag == Slot::Tag::Str) declared.insert(ast_->strAt(p.idx));
            }
        }
        if (n.f[3].tag == Slot::Tag::List) {
            for (const Slot& stmt : ast_->listAt(n.f[3].idx)) {
                scanScopeSlot(stmt, &declared, &used, &nested);
            }
        }
    }

    std::unordered_set<std::string> escapedUnion;
    for (uint32_t g : nested) {
        const Node gn = ast_->nodeAt(g);
        std::unordered_set<std::string> e;
        visitFuncNode(g, gn.kind == NodeKind::LambdaExpr, true, &e);
        escapedUnion.insert(e.begin(), e.end());
    }
    CaptureInfo info;
    info.nested = isNested;
    for (const std::string& nm : escapedUnion) {
        if (declared.count(nm)) info.captured.insert(nm);
    }
    for (const std::string& nm : used) {
        if (!declared.count(nm)) info.freeNames.insert(nm);
    }
    for (const std::string& nm : escapedUnion) {
        if (!declared.count(nm)) info.freeNames.insert(nm);
    }
    captures_[nodeId] = info;

    if (escapedOut) {
        *escapedOut = info.freeNames;
        escapedOut->insert(info.captured.begin(), info.captured.end());
    }
}

void BytecodeCompiler::analyzeCaptures(uint32_t root) {
    captures_.clear();
    const Node rn = ast_->nodeAt(root);
    std::unordered_set<std::string> declared;
    std::unordered_set<std::string> used;
    std::vector<uint32_t> topFuncs;
    if (rn.kind == NodeKind::Start) {
        if (rn.f[0].tag == Slot::Tag::List) {
            for (const Slot& stmt : ast_->listAt(rn.f[0].idx)) {
                scanScopeSlot(stmt, &declared, &used, &topFuncs);
            }
        }
    } else {
        scanScope(root, &declared, &used, &topFuncs);
    }
    for (uint32_t g : topFuncs) {
        const Node gn = ast_->nodeAt(g);
        visitFuncNode(g, gn.kind == NodeKind::LambdaExpr, false, nullptr);
    }
}

// ---------------------------------------------------------------- 编译
// 【F-REST/F-DEFAULTS】形参语法糖签名预扫：可变参下标 + 必填个数。
// 只读影子字段 f[4]/f[5]（parser 只在带糖时写入）——未带糖的函数不进表，
// 因此既有语料的调用点编译路径**逐字节不变**。
void BytecodeCompiler::collectParamSugar(uint32_t root) {
    sugar_.clear();
    methRest_.clear();
    methRestConflict_.clear();
    const Node rn = ast_->nodeAt(root);
    if (rn.kind != NodeKind::Start || rn.f[0].tag != Slot::Tag::List) return;
    for (const Slot& s : ast_->listAt(rn.f[0].idx)) {
        if (s.tag != Slot::Tag::Node) continue;
        const Node st = ast_->nodeAt(s.idx);
        if (st.kind == NodeKind::FuncDeclaration) {
            if (st.f[4].tag == Slot::Tag::Null) continue;
            ParamSugar ps;
            ps.restIdx = st.f[4].tag == Slot::Tag::Int ? (int)st.f[4].ival : -1;
            ps.required = st.f[5].tag == Slot::Tag::Int ? (int)st.f[5].ival : 0;
            sugar_[ast_->strAt(st.f[1].idx)] = ps;
            continue;
        }
        if (st.kind != NodeKind::ClassDeclaration) continue;
        if (st.f[1].tag != Slot::Tag::List) continue;
        // 方法名 → 可变参下标。鸭子类型下同名方法可能来自不同类：下标不一致
        // 就标记冲突、永不打包（宁可退回"多余实参被忽略"的既有无害定价，
        // 也不做可能把用户实参塞进错误槽位的猜测）。
        for (const Slot& ms : ast_->listAt(st.f[1].idx)) {
            if (ms.tag != Slot::Tag::Node) continue;
            const Node m = ast_->nodeAt(ms.idx);
            if (m.kind != NodeKind::Method || m.f[1].tag != Slot::Tag::Str) continue;
            const std::string mname = ast_->strAt(m.f[1].idx);
            const int restIdx =
                m.f[4].tag == Slot::Tag::Int ? (int)m.f[4].ival : -1;
            auto it = methRest_.find(mname);
            if (it == methRest_.end()) {
                methRest_[mname] = restIdx;
            } else if (it->second != restIdx) {
                methRestConflict_.insert(mname);
            }
        }
    }
}

std::shared_ptr<VmCode> BytecodeCompiler::compileAst(uint32_t root,
                                                     const std::string& sourceFile) {
    collectParamSugar(root);
    analyzeCaptures(root);
    auto code = std::make_shared<VmCode>();
    const Node rn = ast_->nodeAt(root);
    if (rn.kind == NodeKind::Start) {
        if (rn.f[0].tag == Slot::Tag::List) {
            compileList(rn.f[0].idx, code.get());
        }
        VmInstr push;
        push.op = VM_PUSH_CONST;
        push.kind = VmInstr::ArgKind::None;
        code->instructions.push_back(push);
        VmInstr pop;
        pop.op = VM_POP_STMT;
        pop.kind = VmInstr::ArgKind::None;
        code->instructions.push_back(pop);
        code->varNames = globalNames_;
        code->varIndex.clear();
        for (size_t i = 0; i < code->varNames.size(); i++) {
            code->varIndex[code->varNames[i]] = (int)i;
        }
    } else {
        compileNode(root, code.get());
        code->varNames = globalNames_;
        code->varIndex.clear();
        for (size_t i = 0; i < code->varNames.size(); i++) {
            code->varIndex[code->varNames[i]] = (int)i;
        }
    }
    code->sourceFile = sourceFile;

    if (!classes_.empty()) {
        code->hasObjMeta = true;
        code->objmeta.fieldIds = objFieldIds_;
        code->objmeta.methodIds = objMethodIds_;
        code->objmeta.fieldOrder = objFieldOrder_;
        code->objmeta.methodOrder = objMethodOrder_;
        code->objmeta.nfields = (int)objFieldIds_.size();
        code->objmeta.nmethods = (int)objMethodIds_.size();
        // 类顺序 = 声明序（Python `self.classes` 是 dict，插入序进产物：
        // qotrt_types[] 的行序是逐字节对拍面，不能靠 unordered_map 的顺序）。
        for (const std::string& cname : objClassOrder_) {
            const ClassInfo& ci = classes_[cname];
            VmObjClass c;
            c.name = cname;
            c.fields = ci.fields;
            for (const auto& m : ci.methods) c.methods.push_back(m);
            code->objmeta.classes.push_back(std::move(c));
        }
    }
    return code;
}

bool BytecodeCompiler::aggressive() const { return true; }  // 由 serialize 前按 code 计算

bool BytecodeCompiler::truthySlot(const Slot& s) const {
    switch (s.tag) {
        case Slot::Tag::Null: return false;
        case Slot::Tag::Bool: return s.ival != 0;
        case Slot::Tag::Int: return s.ival != 0;
        case Slot::Tag::BigInt: {
            const std::string& t = ast_->strAt(s.idx);
            return !(t.empty() || t == "0");
        }
        case Slot::Tag::Float: return s.fval != 0.0;
        case Slot::Tag::Str:
        case Slot::Tag::Bytes: return !ast_->strAt(s.idx).empty();
        case Slot::Tag::List: return !ast_->listAt(s.idx).empty();
        case Slot::Tag::Node: return true;
    }
    return true;
}

void BytecodeCompiler::compileList(uint32_t listId, VmCode* code) {
    // 语句位逐项 `_compile_node`（falsy 项跳过，与 _compile_loop/if 体一致）。
    // 注意：astcomopt 折叠 `if true { ... }` 会在语句位留下**嵌套 list**，
    // 而 Python `_compile_node` 对它走 `PUSH_CONST <list>` 分支（不可达的
    // list 分支不算）→ 序列化为 `<i 0>`。这里逐位复刻，不展开语句。
    const std::vector<Slot> items = ast_->listAt(listId);
    for (const Slot& s : items) {
        if (s.tag == Slot::Tag::Node) {
            compileNode(s.idx, code);
        } else if (s.tag == Slot::Tag::List) {
            // 【F-STMTLIST】语句位上的嵌套 list = astcomopt 折叠 `if 常量` 的产物。
            // 旧口径把它当**值**编（PUSH_CONST <list>）：体内语句一句都不执行（
            // 于是 `if (1) { ... }` 的体被静默丢掉），且残留一个栈值把后续
            // 汇合点的栈模型打乱（`pcN 汇合点栈不一致`）。这里按语句展开 ——
            // 与 _scan_scope 对 list 的递归口径一致。
            compileList(s.idx, code);
        } else if (truthySlot(s)) {
            compileValueSlot(s, code);
        }
    }
}

int BytecodeCompiler::compileFuncValue(VmCode* code, const std::string& funcName,
                                       const std::vector<std::string>& params,
                                       uint32_t bodyListId,
                                       const std::unordered_set<std::string>& captured,
                                       bool nestedFlag, bool cloForm, int* outerEnvOut,
                                       bool bodyIsNull) {
    auto funcCode = std::make_shared<VmCode>();
    funcCode->sourceFile = code->sourceFile;
    funcCode->internFunc(funcName);
    for (const std::string& fn : code->funcNames) funcCode->internFunc(fn);
    funcCode->isFunction = true;
    const bool isNested = !frames_.empty();
    const bool needsEnv = isNested || nestedFlag || !captured.empty();
    if (cloForm) funcCode->cloForm = true;

    for (const std::string& p : params) {
        funcCode->localNames.insert(p);
        funcCode->internVar(p);
    }
    const std::vector<std::string> capSorted = sortedSet(captured);
    if (needsEnv) {
        const int envLocal = funcCode->internVar("__env__");
        funcCode->localNames.insert("__env__");
        VmInstr env;
        env.op = VM_ENV_NEW;
        env.kind = VmInstr::ArgKind::IntPair;
        env.i1 = envLocal;
        env.i2 = (int)capSorted.size();
        funcCode->instructions.push_back(env);
        funcCode->captured = capSorted;
        for (size_t k = 0; k < capSorted.size(); k++) {
            funcCode->capEnvIdx[capSorted[k]] = (int)k;
        }
        for (const std::string& nm : capSorted) {
            auto it = funcCode->varIndex.find(nm);
            if (it == funcCode->varIndex.end()) continue;
            const int pslot = it->second;
            VmInstr pv;
            pv.op = VM_PUSH_VAR;
            pv.kind = VmInstr::ArgKind::Int;
            pv.i1 = pslot;
            funcCode->instructions.push_back(pv);
            VmInstr sv;
            sv.op = VM_STORE_VAR;
            sv.kind = VmInstr::ArgKind::Int;
            sv.i1 = (int)(VM_UPVAL_BIT | ((0u & 0x1FFu) << 20) |
                          ((uint32_t)funcCode->capEnvIdx[nm] & 0xFFFFFu));
            funcCode->instructions.push_back(sv);
        }
    }

    Frame fr;
    for (const std::string& p : params) fr.declared.insert(p);
    fr.envIdx = funcCode->capEnvIdx;
    fr.captured = captured;
    frames_.push_back(std::move(fr));
    try {
        if (bodyIsNull) {
            // Python：body=None 时 _compile_node(None) 先压一个 PUSH_CONST None
            // 再补 return 的 null 尾（两条 PUSH 的参数不同，逐字节可见）。
            VmInstr push;
            push.op = VM_PUSH_CONST;
            push.kind = VmInstr::ArgKind::None;
            funcCode->instructions.push_back(push);
        }
        compileList(bodyListId, funcCode.get());
        bool endsWithReturn = !funcCode->instructions.empty() &&
                              funcCode->instructions.back().op == VM_RETURN;
        if (!endsWithReturn) {
            VmInstr push;
            push.op = VM_PUSH_CONST;
            push.kind = VmInstr::ArgKind::Int;
            push.i1 = VM_NULL_MAGIC;
            funcCode->instructions.push_back(push);
            VmInstr ret;
            ret.op = VM_RETURN;
            funcCode->instructions.push_back(ret);
        }
    } catch (...) {
        frames_.pop_back();
        throw;
    }
    frames_.pop_back();

    const int constIdx = code->addCodeConst(funcCode);
    int outerEnv = -1;
    if (isNested) outerEnv = code->internVar("__env__");
    if (outerEnvOut) *outerEnvOut = outerEnv;
    return constIdx;
}

void BytecodeCompiler::compileLoop(VmCode* code, const Slot& condition, uint32_t bodyListId,
                                   const Slot* incStmt) {
    const int loopStart = (int)code->instructions.size();
    compileValueSlot(condition, code);
    const int jumpOutPos = (int)code->instructions.size();
    {
        VmInstr j;
        j.op = VM_JUMP_IF_FALSE;
        j.kind = VmInstr::ArgKind::Int;
        j.i1 = 0;
        code->instructions.push_back(j);
    }
    LoopInfo info;
    info.start = loopStart;
    info.jumpOutPos = jumpOutPos;
    info.finMark = finallyStack_.size();
    info.tryDepthMark = tryDepth_;
    loopStack_.push_back(info);

    if (bodyListId != UINT32_MAX) compileList(bodyListId, code);
    int contTarget = (int)code->instructions.size();
    if (incStmt && incStmt->tag == Slot::Tag::Node) {
        compileNode(incStmt->idx, code);
    } else {
        contTarget = loopStart;
    }
    {
        VmInstr j;
        j.op = VM_JUMP;
        j.kind = VmInstr::ArgKind::Int;
        j.i1 = loopStart;
        code->instructions.push_back(j);
    }
    const int loopEnd = (int)code->instructions.size();
    LoopInfo done = loopStack_.back();
    loopStack_.pop_back();
    code->instructions[done.jumpOutPos].i1 = loopEnd;
    for (int pos : done.breakPositions) {
        code->instructions[pos].op = VM_BREAK;
        code->instructions[pos].i1 = loopEnd;
    }
    for (int pos : done.continuePositions) {
        code->instructions[pos].op = VM_JUMP;
        code->instructions[pos].i1 = contTarget;
    }
}

void BytecodeCompiler::compileForPlain(VmCode* code, const std::string& varName,
                                       const Slot& rangeExpr, uint32_t bodyListId) {
    forCounter_++;
    const std::string uid = std::to_string(forCounter_);
    const std::string rangeTmp = "__for_range_" + uid;
    {
        const uint32_t v = mk(NodeKind::VarDeclaration, {strSlot(rangeTmp), rangeExpr});
        compileNode(v, code);
    }
    if (rangeIsStaticallyNumeric(rangeExpr)) {
        const std::string idxTmp = "__for_idx_" + uid;
        {
            const uint32_t lit = mk(NodeKind::Literal, {Slot::ofInt(0)});
            const uint32_t v = mk(NodeKind::VarDeclaration,
                                  {strSlot(idxTmp), Slot::ofNode(lit)});
            compileNode(v, code);
        }
        const std::string limitTmp = "__for_limit_" + uid;
        {
            const uint32_t call = mk(NodeKind::FunctionCall,
                                     {strSlot("__iter_len"), argsSlot({idSlot(rangeTmp)})});
            const uint32_t v = mk(NodeKind::VarDeclaration,
                                  {strSlot(limitTmp), Slot::ofNode(call)});
            compileNode(v, code);
        }
        const uint32_t cond = mk(NodeKind::BinaryOp,
                                 {strSlot("<"), idSlot(idxTmp), idSlot(limitTmp)});
        const uint32_t inc = mk(NodeKind::Assignment,
                                {strSlot(idxTmp),
                                 Slot::ofNode(mk(NodeKind::BinaryOp,
                                                 {strSlot("+"), idSlot(idxTmp),
                                                  Slot::ofNode(mk(NodeKind::Literal,
                                                                  {Slot::ofInt(1)}))}))});
        // numeric_body = [assignment var = idx] + body
        std::vector<Slot> bodySlots;
        bodySlots.push_back(Slot::ofNode(mk(NodeKind::Assignment,
                                            {strSlot(varName), idSlot(idxTmp)})));
        if (bodyListId != UINT32_MAX) {
            for (const Slot& s : ast_->listAt(bodyListId)) bodySlots.push_back(s);
        }
        const uint32_t numBody = ast_->list(bodySlots);
        const Slot incSlot = Slot::ofNode(inc);
        compileLoop(code, Slot::ofNode(cond), numBody, &incSlot);
        return;
    }
    // 运行期双分支
    const std::string isnumTmp = "__for_isnum_" + uid;
    {
        const uint32_t call = mk(NodeKind::FunctionCall,
                                 {strSlot("__is_number"), argsSlot({idSlot(rangeTmp)})});
        const uint32_t v = mk(NodeKind::VarDeclaration,
                              {strSlot(isnumTmp), Slot::ofNode(call)});
        compileNode(v, code);
    }
    compileNode(mk(NodeKind::Identifier, {strSlot(isnumTmp)}), code);
    const int jfPos = (int)code->instructions.size();
    {
        VmInstr j;
        j.op = VM_JUMP_IF_FALSE;
        j.kind = VmInstr::ArgKind::Int;
        j.i1 = 0;
        code->instructions.push_back(j);
    }
    const std::string idxTmp = "__for_idx_" + uid;
    {
        const uint32_t lit = mk(NodeKind::Literal, {Slot::ofInt(0)});
        compileNode(mk(NodeKind::VarDeclaration, {strSlot(idxTmp), Slot::ofNode(lit)}),
                    code);
    }
    const std::string limitTmp = "__for_limit_" + uid;
    {
        const uint32_t call = mk(NodeKind::FunctionCall,
                                 {strSlot("__iter_len"), argsSlot({idSlot(rangeTmp)})});
        compileNode(mk(NodeKind::VarDeclaration, {strSlot(limitTmp), Slot::ofNode(call)}),
                    code);
    }
    const uint32_t cond = mk(NodeKind::BinaryOp,
                             {strSlot("<"), idSlot(idxTmp), idSlot(limitTmp)});
    const uint32_t inc = mk(NodeKind::Assignment,
                            {strSlot(idxTmp),
                             Slot::ofNode(mk(NodeKind::BinaryOp,
                                             {strSlot("+"), idSlot(idxTmp),
                                              Slot::ofNode(mk(NodeKind::Literal,
                                                              {Slot::ofInt(1)}))}))});
    std::vector<Slot> bodySlots;
    bodySlots.push_back(
        Slot::ofNode(mk(NodeKind::Assignment, {strSlot(varName), idSlot(idxTmp)})));
    if (bodyListId != UINT32_MAX) {
        for (const Slot& s : ast_->listAt(bodyListId)) bodySlots.push_back(s);
    }
    const uint32_t numBody = ast_->list(bodySlots);
    const Slot incSlot = Slot::ofNode(inc);
    compileLoop(code, Slot::ofNode(cond), numBody, &incSlot);
    const int jmpEndPos = (int)code->instructions.size();
    {
        VmInstr j;
        j.op = VM_JUMP;
        j.kind = VmInstr::ArgKind::Int;
        j.i1 = 0;
        code->instructions.push_back(j);
    }
    const int elsePos = (int)code->instructions.size();
    code->instructions[jfPos].i1 = elsePos;

    const std::string seqTmp = "__for_seq_" + uid;
    {
        const uint32_t call = mk(NodeKind::FunctionCall,
                                 {strSlot("__for_keys"), argsSlot({idSlot(rangeTmp)})});
        compileNode(mk(NodeKind::VarDeclaration, {strSlot(seqTmp), Slot::ofNode(call)}),
                    code);
    }
    const std::string sidxTmp = "__for_sidx_" + uid;
    {
        const uint32_t lit = mk(NodeKind::Literal, {Slot::ofInt(0)});
        compileNode(mk(NodeKind::VarDeclaration, {strSlot(sidxTmp), Slot::ofNode(lit)}),
                    code);
    }
    const std::string slimitTmp = "__for_slimit_" + uid;
    {
        const uint32_t call = mk(NodeKind::FunctionCall,
                                 {strSlot("__iter_len"), argsSlot({idSlot(seqTmp)})});
        compileNode(
            mk(NodeKind::VarDeclaration, {strSlot(slimitTmp), Slot::ofNode(call)}), code);
    }
    const uint32_t scond = mk(NodeKind::BinaryOp,
                              {strSlot("<"), idSlot(sidxTmp), idSlot(slimitTmp)});
    const uint32_t sinc = mk(NodeKind::Assignment,
                             {strSlot(sidxTmp),
                              Slot::ofNode(mk(NodeKind::BinaryOp,
                                              {strSlot("+"), idSlot(sidxTmp),
                                               Slot::ofNode(mk(NodeKind::Literal,
                                                               {Slot::ofInt(1)}))}))});
    std::vector<Slot> sbody;
    sbody.push_back(Slot::ofNode(
        mk(NodeKind::Assignment,
           {strSlot(varName),
            Slot::ofNode(mk(NodeKind::ArrayIndex, {strSlot(seqTmp), idSlot(sidxTmp)}))})));
    if (bodyListId != UINT32_MAX) {
        for (const Slot& s : ast_->listAt(bodyListId)) sbody.push_back(s);
    }
    const uint32_t seqBody = ast_->list(sbody);
    const Slot sincSlot = Slot::ofNode(sinc);
    compileLoop(code, Slot::ofNode(scond), seqBody, &sincSlot);
    const int endPos = (int)code->instructions.size();
    code->instructions[jmpEndPos].i1 = endPos;
}

void BytecodeCompiler::compileForRange(VmCode* code, const std::string& varName,
                                       uint32_t rangeNodeId, uint32_t bodyListId) {
    const Node rn = ast_->nodeAt(rangeNodeId);
    const Slot startExpr = rn.f[0];
    const Slot endExpr = rn.f[1];
    const Slot stepExpr = rn.f[2];
    forCounter_++;
    const std::string uid = std::to_string(forCounter_);
    double stepV = 1.0;
    if (stepExpr.tag == Slot::Tag::Node) stepV = forStepValue(stepExpr, ast_);
    const std::string startTmp = "__for_start_" + uid;
    compileNode(mk(NodeKind::VarDeclaration, {strSlot(startTmp), startExpr}), code);
    const std::string endTmp = "__for_end_" + uid;
    compileNode(mk(NodeKind::VarDeclaration, {strSlot(endTmp), endExpr}), code);
    const std::string idxTmp = "__for_i_" + uid;
    compileNode(mk(NodeKind::VarDeclaration, {strSlot(idxTmp), idSlot(startTmp)}), code);
    const char* cmpOp = stepV > 0 ? "<" : ">";
    const uint32_t cond = mk(NodeKind::BinaryOp,
                             {strSlot(cmpOp), idSlot(idxTmp), idSlot(endTmp)});
    const uint32_t inc = mk(NodeKind::Assignment,
                            {strSlot(idxTmp),
                             Slot::ofNode(mk(NodeKind::BinaryOp,
                                             {strSlot("+"), idSlot(idxTmp),
                                              Slot::ofNode(mk(NodeKind::Literal,
                                                              {Slot::ofFloat(stepV)}))}))});
    std::vector<Slot> bodySlots;
    bodySlots.push_back(
        Slot::ofNode(mk(NodeKind::Assignment, {strSlot(varName), idSlot(idxTmp)})));
    if (bodyListId != UINT32_MAX) {
        for (const Slot& s : ast_->listAt(bodyListId)) bodySlots.push_back(s);
    }
    const uint32_t fullBody = ast_->list(bodySlots);
    const Slot incSlot = Slot::ofNode(inc);
    if (rangeIsStaticallyNumeric(startExpr) && rangeIsStaticallyNumeric(endExpr)) {
        compileLoop(code, Slot::ofNode(cond), fullBody, &incSlot);
    } else {
        const std::string okTmp = "__for_ok_" + uid;
        const uint32_t okExpr = mk(
            NodeKind::BinaryOp,
            {strSlot("&&"),
             Slot::ofNode(mk(NodeKind::FunctionCall,
                             {strSlot("__is_number"), argsSlot({idSlot(startTmp)})})),
             Slot::ofNode(mk(NodeKind::FunctionCall,
                             {strSlot("__is_number"), argsSlot({idSlot(endTmp)})}))});
        compileNode(mk(NodeKind::VarDeclaration, {strSlot(okTmp), Slot::ofNode(okExpr)}),
                    code);
        compileNode(mk(NodeKind::Identifier, {strSlot(okTmp)}), code);
        const int jfPos = (int)code->instructions.size();
        {
            VmInstr j;
            j.op = VM_JUMP_IF_FALSE;
            j.kind = VmInstr::ArgKind::Int;
            j.i1 = 0;
            code->instructions.push_back(j);
        }
        compileLoop(code, Slot::ofNode(cond), fullBody, &incSlot);
        const int endPos = (int)code->instructions.size();
        code->instructions[jfPos].i1 = endPos;
    }
}

void BytecodeCompiler::compileForStepped(VmCode* code, const std::string& varName,
                                         uint32_t rangeNodeId, uint32_t bodyListId) {
    const Node rn = ast_->nodeAt(rangeNodeId);
    const Slot baseExpr = rn.f[0];
    const Slot stepExpr = rn.f[1];
    forCounter_++;
    const std::string uid = std::to_string(forCounter_);
    double stepVal = forStepValue(stepExpr, ast_);
    if (std::floor(stepVal) != stepVal) {
        throw CompileError(
            Diag{4005, Level::Error, "for 序列步长必须是编译期非零整数", "", 0, 0, ""});
    }
    const long long stepV = (long long)stepVal;
    const std::string rangeTmp = "__for_range_" + uid;
    compileNode(mk(NodeKind::VarDeclaration, {strSlot(rangeTmp), baseExpr}), code);
    const std::string isnumTmp = "__for_isnum_" + uid;
    compileNode(mk(NodeKind::VarDeclaration,
                   {strSlot(isnumTmp),
                    Slot::ofNode(mk(NodeKind::FunctionCall,
                                    {strSlot("__is_number"), argsSlot({idSlot(rangeTmp)})}))}),
                code);
    compileNode(mk(NodeKind::Identifier, {strSlot(isnumTmp)}), code);
    const int jfPos = (int)code->instructions.size();
    {
        VmInstr j;
        j.op = VM_JUMP_IF_FALSE;
        j.kind = VmInstr::ArgKind::Int;
        j.i1 = 0;
        code->instructions.push_back(j);
    }
    const std::string idxTmp = "__for_idx_" + uid;
    compileNode(mk(NodeKind::VarDeclaration,
                   {strSlot(idxTmp),
                    Slot::ofNode(mk(NodeKind::Literal, {Slot::ofInt(0)}))}),
                code);
    const char* ncmp = stepV > 0 ? "<" : ">";
    const uint32_t ncond = mk(NodeKind::BinaryOp,
                              {strSlot(ncmp), idSlot(idxTmp), idSlot(rangeTmp)});
    const uint32_t ninc = mk(NodeKind::Assignment,
                             {strSlot(idxTmp),
                              Slot::ofNode(mk(NodeKind::BinaryOp,
                                              {strSlot("+"), idSlot(idxTmp),
                                               Slot::ofNode(mk(NodeKind::Literal,
                                                               {Slot::ofInt(stepV)}))}))});
    std::vector<Slot> nbody;
    nbody.push_back(
        Slot::ofNode(mk(NodeKind::Assignment, {strSlot(varName), idSlot(idxTmp)})));
    if (bodyListId != UINT32_MAX) {
        for (const Slot& s : ast_->listAt(bodyListId)) nbody.push_back(s);
    }
    const uint32_t nbodyList = ast_->list(nbody);
    const Slot nincSlot = Slot::ofNode(ninc);
    compileLoop(code, Slot::ofNode(ncond), nbodyList, &nincSlot);
    const int jmpEndPos = (int)code->instructions.size();
    {
        VmInstr j;
        j.op = VM_JUMP;
        j.kind = VmInstr::ArgKind::Int;
        j.i1 = 0;
        code->instructions.push_back(j);
    }
    const int elsePos = (int)code->instructions.size();
    code->instructions[jfPos].i1 = elsePos;

    const std::string seqTmp = "__for_seq_" + uid;
    compileNode(mk(NodeKind::VarDeclaration,
                   {strSlot(seqTmp),
                    Slot::ofNode(mk(NodeKind::FunctionCall,
                                    {strSlot("__for_keys"), argsSlot({idSlot(rangeTmp)})}))}),
                code);
    const std::string limitTmp = "__for_limit_" + uid;
    compileNode(mk(NodeKind::VarDeclaration,
                   {strSlot(limitTmp),
                    Slot::ofNode(mk(NodeKind::FunctionCall,
                                    {strSlot("__iter_len"), argsSlot({idSlot(seqTmp)})}))}),
                code);
    const std::string sidxTmp = "__for_sidx_" + uid;
    uint32_t scond = 0;
    if (stepV > 0) {
        compileNode(mk(NodeKind::VarDeclaration,
                       {strSlot(sidxTmp),
                        Slot::ofNode(mk(NodeKind::Literal, {Slot::ofInt(0)}))}),
                    code);
        scond = mk(NodeKind::BinaryOp,
                   {strSlot("<"), idSlot(sidxTmp), idSlot(limitTmp)});
    } else {
        const uint32_t init = mk(NodeKind::BinaryOp,
                                 {strSlot("-"), idSlot(limitTmp),
                                  Slot::ofNode(mk(NodeKind::Literal, {Slot::ofInt(1)}))});
        compileNode(
            mk(NodeKind::VarDeclaration, {strSlot(sidxTmp), Slot::ofNode(init)}), code);
        scond = mk(NodeKind::BinaryOp,
                   {strSlot(">="), idSlot(sidxTmp),
                    Slot::ofNode(mk(NodeKind::Literal, {Slot::ofInt(0)}))});
    }
    const uint32_t sinc = mk(NodeKind::Assignment,
                             {strSlot(sidxTmp),
                              Slot::ofNode(mk(NodeKind::BinaryOp,
                                              {strSlot("+"), idSlot(sidxTmp),
                                               Slot::ofNode(mk(NodeKind::Literal,
                                                               {Slot::ofInt(stepV)}))}))});
    std::vector<Slot> sbody;
    sbody.push_back(Slot::ofNode(
        mk(NodeKind::Assignment,
           {strSlot(varName),
            Slot::ofNode(mk(NodeKind::ArrayIndex, {strSlot(seqTmp), idSlot(sidxTmp)}))})));
    if (bodyListId != UINT32_MAX) {
        for (const Slot& s : ast_->listAt(bodyListId)) sbody.push_back(s);
    }
    const uint32_t sbodyList = ast_->list(sbody);
    const Slot sincSlot = Slot::ofNode(sinc);
    compileLoop(code, Slot::ofNode(scond), sbodyList, &sincSlot);
    const int endPos = (int)code->instructions.size();
    code->instructions[jmpEndPos].i1 = endPos;
}

void BytecodeCompiler::compileMethodCallAsFunction(const Slot& node, VmCode* code,
                                                   bool isStatement) {
    const Node n = ast_->nodeAt(node.idx);
    const Slot caller = n.f[0];
    const std::string methodName = ast_->strAt(n.f[1].idx);
    const Slot args = n.f[2];
    if (caller.tag == Slot::Tag::Node) compileNode(caller.idx, code);
    int argCount = 1;
    // 【F-REST】方法可变参打包（同名方法签名一致时才做，见 collectParamSugar）。
    int restIdx = -1;
    {
        auto it = methRest_.find(methodName);
        if (it != methRest_.end() && it->second >= 0 &&
            !methRestConflict_.count(methodName)) {
            if (args.tag == Slot::Tag::List &&
                (int)ast_->listAt(args.idx).size() > it->second) {
                restIdx = it->second;
            }
        }
    }
    if (restIdx >= 0 && args.tag == Slot::Tag::List) {
        const std::vector<Slot> items = ast_->listAt(args.idx);
        std::vector<Slot> extras;
        for (size_t k = 0; k < items.size(); k++) {
            if ((int)k < restIdx) {
                if (items[k].tag == Slot::Tag::Node) {
                    compileNode(items[k].idx, code);
                } else {
                    compileValueSlot(items[k], code);
                }
                argCount++;
            } else {
                extras.push_back(items[k]);
            }
        }
        const uint32_t arr =
            mk(NodeKind::Array, {Slot::ofList(ast_->list(std::move(extras)))});
        compileNode(arr, code);
        argCount++;
    } else if (args.tag == Slot::Tag::List) {
        for (const Slot& a : ast_->listAt(args.idx)) {
            if (a.tag == Slot::Tag::Node) {
                compileNode(a.idx, code);
                argCount++;
            }
        }
    }
    const int funcIdx = code->internFunc(methodName);
    const int mid = objMethodId(methodName);
    VmInstr ins;
    ins.op = VM_CALL_OMETHOD;
    ins.kind = VmInstr::ArgKind::IntPair;
    ins.i1 = funcIdx;
    ins.i2 = argCount;
    // 三元组：CALL_OMETHOD 的 arg 是 (func_idx, argc, mid)。
    // Python 的 _serialize_arg 只支持 2 元组 —— 这里用 StrInt 之外的
    // 第三通道：i1/i2 + s（mid 存 s，序列化时特殊处理）。
    ins.s = std::to_string(mid);
    code->instructions.push_back(ins);
    if (isStatement) {
        VmInstr pop;
        pop.op = VM_POP_STMT;
        code->instructions.push_back(pop);
    }
}

void BytecodeCompiler::compileArrayIndexForAssign(const Slot& node, VmCode* code) {
    if (node.tag != Slot::Tag::Node) return;
    const Node n = ast_->nodeAt(node.idx);
    if (n.kind == NodeKind::ArrayIndex) {
        const std::string name = ast_->strAt(n.f[0].idx);
        compileNode(mk(NodeKind::Identifier, {strSlot(name)}), code);
        compileNode(n.f[1].idx, code);
    } else if (n.kind == NodeKind::ArrayIndexChain) {
        compileArrayIndexForAssign(n.f[0], code);
        compileNode(n.f[1].idx, code);
        VmInstr g;
        g.op = VM_INDEX_GET;
        code->instructions.push_back(g);
    } else {
        compileNode(node.idx, code);
    }
}

void BytecodeCompiler::compileArrayIndexChainForAssign(const Slot& node, VmCode* code) {
    if (node.tag != Slot::Tag::Node) return;
    const Node n = ast_->nodeAt(node.idx);
    if (n.kind == NodeKind::ArrayIndexChain) {
        const Slot base = n.f[0];
        if (base.tag == Slot::Tag::Node &&
            ast_->nodeAt(base.idx).kind == NodeKind::ArrayIndexChain) {
            compileArrayIndexChainForAssign(base, code);
        } else {
            compileArrayIndexForAssign(base, code);
        }
        VmInstr g;
        g.op = VM_INDEX_GET;
        code->instructions.push_back(g);
        compileNode(n.f[1].idx, code);
    } else if (n.kind == NodeKind::ArrayIndex) {
        const std::string name = ast_->strAt(n.f[0].idx);
        compileNode(mk(NodeKind::Identifier, {strSlot(name)}), code);
        compileNode(n.f[1].idx, code);
    } else {
        compileNode(node.idx, code);
    }
}

// Python `_compile_node(x)` 的 Slot 版：astcomopt 的短 tuple 让表达式位可以是
// None（或字面 null 被抹成 None）→ PUSH_CONST None；标量 → 常量压栈。
void BytecodeCompiler::compileValueSlot(const Slot& s, VmCode* code) {
    if (s.tag == Slot::Tag::Node) {
        compileNode(s.idx, code);
        return;
    }
    if (s.tag == Slot::Tag::Null) {
        VmInstr push;
        push.op = VM_PUSH_CONST;
        push.kind = VmInstr::ArgKind::None;
        code->instructions.push_back(push);
        return;
    }
    if (s.tag == Slot::Tag::List) {
        // Python `_compile_node` 对非 tuple 走 `PUSH_CONST <值>`：语句块 list
        // 落进表达式位时值就是 list 本身，`_serialize_arg` 不支持 → `<i 0>`。
        // （`_compile_node` 里的 `isinstance(node, list)` 分支在既有实现中
        // 不可达 —— 被前面的 `not isinstance(node, tuple)` 截走。）
        VmInstr push;
        push.op = VM_PUSH_CONST;
        push.kind = VmInstr::ArgKind::Int;
        push.i1 = 0;
        code->instructions.push_back(push);
        return;
    }
    VmConst c;
    switch (s.tag) {
        case Slot::Tag::Bool:
            c.kind = VmConst::Kind::Bool;
            c.b = s.ival != 0;
            break;
        case Slot::Tag::Int:
            c.kind = VmConst::Kind::Int;
            c.i = s.ival;
            break;
        case Slot::Tag::BigInt:
            // 越出 i64 的整数字面量：与 Python 侧一致落 double（Python 的
            // `float(2^63)`）。旧实现 strtoll 静默饱和到 INT64_MAX —— 那会让
            // `-9223372036854775808` 变成 -9223372036854775807（S3 起来后
            // int 语义下才暴露的既有缺口；S3 前 double 化恰好掩盖了它）。
            c.kind = VmConst::Kind::Double;
            c.d = std::strtod(ast_->strAt(s.idx).c_str(), nullptr);
            break;
        case Slot::Tag::Float:
            c.kind = VmConst::Kind::Double;
            c.d = s.fval;
            break;
        case Slot::Tag::Str:
            c.kind = VmConst::Kind::String;
            c.s = ast_->strAt(s.idx);
            break;
        case Slot::Tag::Bytes:
            c.kind = VmConst::Kind::Bytes;
            c.s = ast_->strAt(s.idx);
            break;
        default: break;
    }
    const int idx = code->internConst(c);
    VmInstr push;
    push.op = VM_PUSH_CONST;
    push.kind = VmInstr::ArgKind::Int;
    push.i1 = idx;
    code->instructions.push_back(push);
}

void BytecodeCompiler::compileNode(uint32_t nodeId, VmCode* code, bool isLvalue) {
    const Node n = ast_->nodeAt(nodeId);  // 值拷贝（后续 mk 可能让 arena 扩容）
    switch (n.kind) {
        case NodeKind::Literal: {
            const Slot v = n.f[0];
            if (v.tag == Slot::Tag::Null) {
                VmInstr ins;
                ins.op = VM_PUSH_CONST;
                ins.kind = VmInstr::ArgKind::Int;
                ins.i1 = VM_NULL_MAGIC;
                code->instructions.push_back(ins);
            } else {
                VmConst c;
                if (v.tag == Slot::Tag::Bool) {
                    c.kind = VmConst::Kind::Bool;
                    c.b = v.ival != 0;
                } else if (v.tag == Slot::Tag::Int) {
                    c.kind = VmConst::Kind::Int;
                    c.i = v.ival;
                } else if (v.tag == Slot::Tag::BigInt) {
                    // 越出 i64 的整数字面量：与 Python 侧一致落 double（同
                    // compileValue 里的 BigInt 分支；旧实现 strtoll 饱和成
                    // INT64_MAX 会让 `-9223372036854775808` 少 1）。
                    c.kind = VmConst::Kind::Double;
                    c.d = std::strtod(ast_->strAt(v.idx).c_str(), nullptr);
                } else if (v.tag == Slot::Tag::Float) {
                    c.kind = VmConst::Kind::Double;
                    c.d = v.fval;
                } else if (v.tag == Slot::Tag::Str) {
                    c.kind = VmConst::Kind::String;
                    c.s = ast_->strAt(v.idx);
                } else if (v.tag == Slot::Tag::Bytes) {
                    c.kind = VmConst::Kind::Bytes;
                    c.s = ast_->strAt(v.idx);
                } else {
                    c.kind = VmConst::Kind::None;
                }
                const int idx = code->internConst(c);
                VmInstr ins;
                ins.op = VM_PUSH_CONST;
                ins.kind = VmInstr::ArgKind::Int;
                ins.i1 = idx;
                code->instructions.push_back(ins);
            }
            break;
        }
        case NodeKind::Identifier: {
            const std::string name = ast_->strAt(n.f[0].idx);
            const int varIdx = varOperand(code, name);
            VmInstr ins;
            ins.op = isLvalue ? VM_PUSH_CONST : VM_PUSH_VAR;
            ins.kind = VmInstr::ArgKind::Int;
            ins.i1 = varIdx;
            code->instructions.push_back(ins);
            break;
        }
        case NodeKind::BinaryOp: {
            const std::string op = n.f[0].tag == Slot::Tag::Str ? ast_->strAt(n.f[0].idx) : "";
            // 【F-SUGAR】空值合并 `a ?? b`：a 为 null 时取 b，否则取 a。
            // 短路且 a 只求值一次（存入临时槽），用现有 VM 指令实现，
            // 三后端（interp/C/native）自动获得同一语义。
            if (op == "??") {
                ternCounter_++;
                const std::string tmpA = "__coalesce_a_" + std::to_string(ternCounter_);
                const std::string tmpR = "__coalesce_r_" + std::to_string(ternCounter_);
                const int slotA = varOperand(code, tmpA, true);
                const int slotR = varOperand(code, tmpR, true);
                compileValueSlot(n.f[1], code);          // push a
                { VmInstr st; st.op = VM_STORE_VAR; st.kind = VmInstr::ArgKind::Int;
                  st.i1 = slotA; code->instructions.push_back(st); }  // tmpA = a
                { VmInstr p; p.op = VM_PUSH_VAR; p.kind = VmInstr::ArgKind::Int;
                  p.i1 = slotA; code->instructions.push_back(p); }    // push a
                { VmInstr p; p.op = VM_PUSH_CONST; p.kind = VmInstr::ArgKind::None;
                  code->instructions.push_back(p); }                  // push null
                { VmInstr b; b.op = VM_BINARY_OP; b.kind = VmInstr::ArgKind::Int;
                  b.i1 = 11 /* OP_EQ */; code->instructions.push_back(b); }  // a == null
                const int jfPos = (int)code->instructions.size();
                { VmInstr j; j.op = VM_JUMP_IF_FALSE; j.kind = VmInstr::ArgKind::Int;
                  j.i1 = 0; code->instructions.push_back(j); }        // not null -> else
                compileValueSlot(n.f[2], code);          // push b
                { VmInstr st; st.op = VM_STORE_VAR; st.kind = VmInstr::ArgKind::Int;
                  st.i1 = slotR; code->instructions.push_back(st); }  // tmpR = b
                const int jmpPos = (int)code->instructions.size();
                { VmInstr j; j.op = VM_JUMP; j.kind = VmInstr::ArgKind::Int;
                  j.i1 = 0; code->instructions.push_back(j); }
                const int elsePos = (int)code->instructions.size();
                code->instructions[jfPos].i1 = elsePos;
                { VmInstr p; p.op = VM_PUSH_VAR; p.kind = VmInstr::ArgKind::Int;
                  p.i1 = slotA; code->instructions.push_back(p); }    // push a
                { VmInstr st; st.op = VM_STORE_VAR; st.kind = VmInstr::ArgKind::Int;
                  st.i1 = slotR; code->instructions.push_back(st); }  // tmpR = a
                const int endPos = (int)code->instructions.size();
                code->instructions[jmpPos].i1 = endPos;
                { VmInstr p; p.op = VM_PUSH_VAR; p.kind = VmInstr::ArgKind::Int;
                  p.i1 = slotR; code->instructions.push_back(p); }    // push result
                break;
            }
            compileValueSlot(n.f[1], code);
            compileValueSlot(n.f[2], code);
            static const std::unordered_map<std::string, int> kMap = {
                {"+", 1},  {"-", 2},  {"*", 3},  {"/", 4},  {"%", 5},  {"^", 6},
                {">", 7},  {"<", 8},  {">=", 9}, {"<=", 10}, {"==", 11}, {"!=", 12},
                {"AND", 13}, {"&&", 13}, {"OR", 14}, {"||", 14}};
            int opCode = 0;
            auto it = kMap.find(op);
            if (it != kMap.end()) opCode = it->second;
            VmInstr ins;
            ins.op = VM_BINARY_OP;
            ins.kind = VmInstr::ArgKind::Int;
            ins.i1 = opCode;
            code->instructions.push_back(ins);
            break;
        }
        case NodeKind::UnaryOp: {
            const std::string op = ast_->strAt(n.f[0].idx);
            compileValueSlot(n.f[1], code);
            int opCode = 0;
            if (op == "UMINUS") opCode = 1;
            else if (op == "!" || op == "NOT") opCode = 2;
            VmInstr ins;
            ins.op = VM_UNARY_OP;
            ins.kind = VmInstr::ArgKind::Int;
            ins.i1 = opCode;
            code->instructions.push_back(ins);
            break;
        }
        case NodeKind::Parenthesized:
            compileValueSlot(n.f[0], code);
            break;
        case NodeKind::VarDeclaration: {
            const std::string name = n.f[0].tag == Slot::Tag::Str ? ast_->strAt(n.f[0].idx) : "";
            compileValueSlot(n.f[1], code);
            const int varIdx = varOperand(code, name, true);
            VmInstr ins;
            ins.op = VM_STORE_VAR;
            ins.kind = VmInstr::ArgKind::Int;
            ins.i1 = varIdx;
            code->instructions.push_back(ins);
            if (frames_.empty()) topVars_.insert(name);
            break;
        }
        case NodeKind::TypedVarDeclaration: {
            const std::string name = ast_->strAt(n.f[1].idx);
            const NativeType nt = nativeTypeFromKeyword(ast_->strAt(n.f[0].idx));
            compileValueSlot(n.f[2], code);
            const int varIdx = varOperand(code, name, true);
            VmInstr ins;
            ins.op = VM_STORE_VAR;
            ins.kind = VmInstr::ArgKind::Int;
            ins.i1 = varIdx;
            code->instructions.push_back(ins);
            if (frames_.empty()) {
                code->nativeVarTypes["@g:" + std::to_string(internGlobal(name))] = nt;
            } else {
                code->nativeVarTypes[name] = nt;
            }
            if (frames_.empty()) topVars_.insert(name);
            break;
        }
        case NodeKind::Annotation:
            break;
        case NodeKind::StaticMethodCall: {
            const std::string methodName = ast_->strAt(n.f[1].idx);
            compileNode(n.f[0].idx, code);
            int argCount = 1;
            if (n.f[2].tag == Slot::Tag::List) {
                for (const Slot& a : ast_->listAt(n.f[2].idx)) {
                    if (a.tag == Slot::Tag::Node) {
                        compileNode(a.idx, code);
                        argCount++;
                    }
                }
            }
            const int funcIdx = code->internFunc(methodName);
            VmInstr ins;
            ins.op = VM_CALL_STATIC;
            ins.kind = VmInstr::ArgKind::IntPair;
            ins.i1 = funcIdx;
            ins.i2 = argCount;
            code->instructions.push_back(ins);
            break;
        }
        case NodeKind::StaticMethodCallStatement:
            compileNode(n.f[0].idx, code);
            code->instructions.push_back(noArg(VM_POP_STMT));
            break;
        case NodeKind::ConstDeclaration: {
            const std::string name = ast_->strAt(n.f[0].idx);
            compileValueSlot(n.f[1], code);
            const int varIdx = varOperand(code, name, true);
            VmInstr ins;
            ins.op = VM_STORE_CONST;
            ins.kind = VmInstr::ArgKind::Int;
            ins.i1 = varIdx;
            code->instructions.push_back(ins);
            if (frames_.empty()) topVars_.insert(name);
            break;
        }
        case NodeKind::Assignment: {
            const std::string name = ast_->strAt(n.f[0].idx);
            compileValueSlot(n.f[1], code);
            const int varIdx = varOperand(code, name);
            VmInstr ins;
            ins.op = VM_STORE_VAR;
            ins.kind = VmInstr::ArgKind::Int;
            ins.i1 = varIdx;
            code->instructions.push_back(ins);
            break;
        }
        case NodeKind::Array: {
            // Python：count = len(elements)（None 元素也占位），逐个 _compile_node
            std::vector<Slot> items;
            if (n.f[0].tag == Slot::Tag::List) items = ast_->listAt(n.f[0].idx);
            for (const Slot& e : items) compileValueSlot(e, code);
            const int count = (int)items.size();
            VmInstr ins;
            ins.op = VM_MAKE_ARRAY;
            ins.kind = VmInstr::ArgKind::Int;
            ins.i1 = count;
            code->instructions.push_back(ins);
            break;
        }
        case NodeKind::ArrayDeclaration: {
            const std::string name = ast_->strAt(n.f[0].idx);
            std::vector<Slot> items;
            if (n.f[1].tag == Slot::Tag::List) items = ast_->listAt(n.f[1].idx);
            for (const Slot& e : items) compileValueSlot(e, code);
            const int count = (int)items.size();
            VmInstr mkIns;
            mkIns.op = VM_MAKE_ARRAY;
            mkIns.kind = VmInstr::ArgKind::Int;
            mkIns.i1 = count;
            code->instructions.push_back(mkIns);
            const int varIdx = varOperand(code, name, true);
            VmInstr st;
            st.op = VM_STORE_VAR;
            st.kind = VmInstr::ArgKind::Int;
            st.i1 = varIdx;
            code->instructions.push_back(st);
            if (frames_.empty()) topVars_.insert(name);
            break;
        }
        case NodeKind::Dict: {
            int count = 0;
            if (n.f[0].tag == Slot::Tag::List) {
                for (const Slot& e : ast_->listAt(n.f[0].idx)) {
                    if (e.tag != Slot::Tag::Node) continue;
                    const Node entry = ast_->nodeAt(e.idx);
                    compileValueSlot(entry.f[0], code);
                    compileValueSlot(entry.f[1], code);
                    count++;
                }
            }
            VmInstr ins;
            ins.op = VM_MAKE_DICT;
            ins.kind = VmInstr::ArgKind::Int;
            ins.i1 = count;
            code->instructions.push_back(ins);
            break;
        }
        case NodeKind::DictDeclaration: {
            const std::string name = ast_->strAt(n.f[0].idx);
            int count = 0;
            if (n.f[1].tag == Slot::Tag::List) {
                for (const Slot& e : ast_->listAt(n.f[1].idx)) {
                    if (e.tag != Slot::Tag::Node) continue;
                    const Node entry = ast_->nodeAt(e.idx);
                    compileValueSlot(entry.f[0], code);
                    compileValueSlot(entry.f[1], code);
                    count++;
                }
            }
            VmInstr mkIns;
            mkIns.op = VM_MAKE_DICT;
            mkIns.kind = VmInstr::ArgKind::Int;
            mkIns.i1 = count;
            code->instructions.push_back(mkIns);
            const int varIdx = varOperand(code, name, true);
            VmInstr st;
            st.op = VM_STORE_VAR;
            st.kind = VmInstr::ArgKind::Int;
            st.i1 = varIdx;
            code->instructions.push_back(st);
            if (frames_.empty()) topVars_.insert(name);
            break;
        }
        case NodeKind::ArrayIndex: {
            const std::string name = ast_->strAt(n.f[0].idx);
            compileNode(mk(NodeKind::Identifier, {strSlot(name)}), code);
            compileValueSlot(n.f[1], code);
            code->instructions.push_back(noArg(VM_INDEX_GET));
            break;
        }
        case NodeKind::ArrayIndexChain:
            compileValueSlot(n.f[0], code);
            compileValueSlot(n.f[1], code);
            code->instructions.push_back(noArg(VM_INDEX_GET));
            break;
        case NodeKind::ArrayAssignment: {
            const Slot arrayPart = n.f[0];
            compileValueSlot(n.f[1], code);
            if (arrayPart.tag == Slot::Tag::Node &&
                ast_->nodeAt(arrayPart.idx).kind == NodeKind::ArrayIndexChain) {
                compileArrayIndexChainForAssign(arrayPart, code);
            } else {
                compileArrayIndexForAssign(arrayPart, code);
            }
            code->instructions.push_back(noArg(VM_INDEX_SET));
            break;
        }
        case NodeKind::FunctionCall: {
            const std::string funcName = ast_->strAt(n.f[0].idx);
            auto classIt = classes_.find(funcName);
            if (classIt != classes_.end()) {
                const std::string ctorName = funcName + "__ctor";
                int argCount = 0;
                if (n.f[1].tag == Slot::Tag::List) {
                    for (const Slot& a : ast_->listAt(n.f[1].idx)) {
                        if (a.tag == Slot::Tag::Node) {
                            compileNode(a.idx, code);
                            argCount++;
                        }
                    }
                }
                const int funcIdx = code->internFunc(ctorName);
                VmInstr ins;
                ins.op = VM_CALL;
                ins.kind = VmInstr::ArgKind::IntPair;
                ins.i1 = funcIdx;
                ins.i2 = argCount;
                code->instructions.push_back(ins);
                break;
            }
            bool isDynamic = false;
            if (!builtinTypeHints().count(funcName)) {
                if (!frames_.empty()) {
                    bool found = false;
                    for (size_t i = frames_.size(); i-- > 0;) {
                        if (frames_[i].declared.count(funcName)) {
                            isDynamic = !frames_[i].funcs.count(funcName);
                            found = true;
                            break;
                        }
                    }
                    if (!found) isDynamic = topVars_.count(funcName) > 0;
                } else if (topVars_.count(funcName)) {
                    isDynamic = true;
                }
            }
            int argCount = 0;
            // 【F-REST】可变参数实参打包：静态可解析的目标函数带 rest 形参时，
            // 前 nNamed 个实参按位传，**其余打包成一个数组**传最后一个槽。
            // 求值顺序不变（逐个 compileNode，数组元素按原顺序 MAKE_ARRAY）。
            const ParamSugar* sugar = nullptr;
            if (!isDynamic) {
                auto sIt = sugar_.find(funcName);
                if (sIt != sugar_.end()) sugar = &sIt->second;
            }
            const bool packRest =
                sugar != nullptr && sugar->restIdx >= 0 &&
                n.f[1].tag == Slot::Tag::List &&
                (int)ast_->listAt(n.f[1].idx).size() > sugar->restIdx;
            if (packRest) {
                const std::vector<Slot> items = ast_->listAt(n.f[1].idx);
                std::vector<Slot> extras;
                for (size_t k = 0; k < items.size(); k++) {
                    if ((int)k < sugar->restIdx) {
                        if (items[k].tag == Slot::Tag::Node) {
                            compileNode(items[k].idx, code);
                            argCount++;
                        } else {
                            compileValueSlot(items[k], code);
                            argCount++;
                        }
                    } else {
                        extras.push_back(items[k]);
                    }
                }
                const uint32_t arr = mk(NodeKind::Array,
                                        {Slot::ofList(ast_->list(std::move(extras)))});
                compileNode(arr, code);
                argCount++;
            } else if (n.f[1].tag == Slot::Tag::List) {
                for (const Slot& a : ast_->listAt(n.f[1].idx)) {
                    if (a.tag == Slot::Tag::Node) {
                        compileNode(a.idx, code);
                        argCount++;
                    }
                }
            }
            if (isDynamic) {
                const int varIdx = varOperand(code, funcName);
                VmInstr ins;
                ins.op = VM_CALL_VALUE;
                ins.kind = VmInstr::ArgKind::IntPair;
                ins.i1 = varIdx;
                ins.i2 = argCount;
                code->instructions.push_back(ins);
            } else {
                const int funcIdx = code->internFunc(funcName);
                VmInstr ins;
                ins.op = VM_CALL;
                ins.kind = VmInstr::ArgKind::IntPair;
                ins.i1 = funcIdx;
                ins.i2 = argCount;
                code->instructions.push_back(ins);
            }
            break;
        }
        case NodeKind::FunctionCallStatement:
            compileNode(n.f[0].idx, code);
            code->instructions.push_back(noArg(VM_POP_STMT));
            break;
        case NodeKind::MethodCall:
            // 传节点自身（method_call 形态：receiver/name/args 在 f[0..2]），
            // 不是 f[0]（那是 receiver）。
            compileMethodCallAsFunction(Slot::ofNode(nodeId), code, false);
            break;
        case NodeKind::MethodCallStatement:
            // f[0] 是内嵌的 method_call 节点。
            compileMethodCallAsFunction(n.f[0], code, true);
            break;
        case NodeKind::ClassDeclaration:
            compileClassDeclaration(nodeId, code);
            break;
        case NodeKind::FieldAccess:
            compileValueSlot(n.f[0], code);
            {
                const int fid = objFieldId(ast_->strAt(n.f[1].idx));
                VmInstr ins;
                ins.op = VM_FIELD_GET;
                ins.kind = VmInstr::ArgKind::Int;
                ins.i1 = fid;
                code->instructions.push_back(ins);
            }
            break;
        case NodeKind::FieldAssignment:
            compileValueSlot(n.f[2], code);
            compileValueSlot(n.f[0], code);
            {
                const int fid = objFieldId(ast_->strAt(n.f[1].idx));
                VmInstr ins;
                ins.op = VM_FIELD_SET;
                ins.kind = VmInstr::ArgKind::Int;
                ins.i1 = fid;
                code->instructions.push_back(ins);
            }
            break;
        case NodeKind::TernaryExpr: {
            ternCounter_++;
            const std::string tmp = "__tern_" + std::to_string(ternCounter_);
            compileValueSlot(n.f[0], code);
            const int jfPos = (int)code->instructions.size();
            {
                VmInstr j;
                j.op = VM_JUMP_IF_FALSE;
                j.kind = VmInstr::ArgKind::Int;
                j.i1 = 0;
                code->instructions.push_back(j);
            }
            compileValueSlot(n.f[1], code);
            {
                VmInstr st;
                st.op = VM_STORE_VAR;
                st.kind = VmInstr::ArgKind::Int;
                st.i1 = varOperand(code, tmp, true);
                code->instructions.push_back(st);
            }
            const int jmpPos = (int)code->instructions.size();
            {
                VmInstr j;
                j.op = VM_JUMP;
                j.kind = VmInstr::ArgKind::Int;
                j.i1 = 0;
                code->instructions.push_back(j);
            }
            const int elsePos = (int)code->instructions.size();
            code->instructions[jfPos].i1 = elsePos;
            compileValueSlot(n.f[2], code);
            {
                VmInstr st;
                st.op = VM_STORE_VAR;
                st.kind = VmInstr::ArgKind::Int;
                st.i1 = varOperand(code, tmp);
                code->instructions.push_back(st);
            }
            const int endPos = (int)code->instructions.size();
            code->instructions[jmpPos].i1 = endPos;
            {
                VmInstr pv;
                pv.op = VM_PUSH_VAR;
                pv.kind = VmInstr::ArgKind::Int;
                pv.i1 = varOperand(code, tmp);
                code->instructions.push_back(pv);
            }
            break;
        }
        case NodeKind::IfStatement: {
            compileValueSlot(n.f[0], code);
            const int jifPos = (int)code->instructions.size();
            {
                VmInstr j;
                j.op = VM_JUMP_IF_FALSE;
                j.kind = VmInstr::ArgKind::Int;
                j.i1 = 0;
                code->instructions.push_back(j);
            }
            if (n.f[1].tag == Slot::Tag::List) compileList(n.f[1].idx, code);
            const int jtePos = (int)code->instructions.size();
            {
                VmInstr j;
                j.op = VM_JUMP;
                j.kind = VmInstr::ArgKind::Int;
                j.i1 = 0;
                code->instructions.push_back(j);
            }
            code->instructions[jifPos].i1 = (int)code->instructions.size();
            std::vector<int> eifEnds;
            if (n.f[2].tag == Slot::Tag::List) {
                for (const Slot& ec : ast_->listAt(n.f[2].idx)) {
                    if (ec.tag != Slot::Tag::Node) continue;
                    const Node en = ast_->nodeAt(ec.idx);
                    Slot eifCond;
                    uint32_t eifBlock = UINT32_MAX;
                    if (en.kind == NodeKind::EifClause) {
                        eifCond = en.f[0];
                        eifBlock = en.f[1].tag == Slot::Tag::List ? en.f[1].idx : UINT32_MAX;
                    }
                    if (eifCond.tag == Slot::Tag::Node) compileNode(eifCond.idx, code);
                    const int ejif = (int)code->instructions.size();
                    {
                        VmInstr j;
                        j.op = VM_JUMP_IF_FALSE;
                        j.kind = VmInstr::ArgKind::Int;
                        j.i1 = 0;
                        code->instructions.push_back(j);
                    }
                    if (eifBlock != UINT32_MAX) compileList(eifBlock, code);
                    const int ejte = (int)code->instructions.size();
                    {
                        VmInstr j;
                        j.op = VM_JUMP;
                        j.kind = VmInstr::ArgKind::Int;
                        j.i1 = 0;
                        code->instructions.push_back(j);
                    }
                    code->instructions[ejif].i1 = (int)code->instructions.size();
                    eifEnds.push_back(ejte);
                }
            }
            if (n.f[3].tag == Slot::Tag::Node) {
                const Node en = ast_->nodeAt(n.f[3].idx);
                if (en.kind == NodeKind::ElseClause && en.f[0].tag == Slot::Tag::List) {
                    compileList(en.f[0].idx, code);
                }
            }
            const int endPos = (int)code->instructions.size();
            code->instructions[jtePos].i1 = endPos;
            for (int p : eifEnds) code->instructions[p].i1 = endPos;
            break;
        }
        case NodeKind::WhileStatement: {
            uint32_t bodyList = n.f[1].tag == Slot::Tag::List ? n.f[1].idx : UINT32_MAX;
            compileLoop(code, n.f[0], bodyList, nullptr);
            break;
        }
        case NodeKind::StopStatement:
            if (loopStack_.empty()) {
                throw CompileError(
                    Diag{4005, Level::Error, "stop 语句只能在循环内使用", "", 0, 0, ""});
            }
            {
                // 【F-FINALLY】循环内建立的 finally 无法在 stop 处内联执行：
                // C/native 的着陆点链在「块作用域 + 线性块布局」下只能靠
                // 「跳转跨边界时摘链」维护，中途退出会让同一个着陆点对象在
                // 栈上被复用（qld.prev = 自身）→ 着陆链成环 → 函数出口的
                // restore 死循环。**静态可判 → 编译期致命**（绝不静默错跑）。
                if (finallyStack_.size() > loopStack_.back().finMark) {
                    throw CompileError(Diag{
                        4005, Level::Error,
                        "try-finally 体内不能用 stop 跳出循环（请用标志位在 finally 之后判断）",
                        "", 0, 0, ""});
                }
                const int pos = (int)code->instructions.size();
                VmInstr br;
                br.op = VM_BREAK;
                br.kind = VmInstr::ArgKind::Int;
                br.i1 = 0;
                code->instructions.push_back(br);
                loopStack_.back().breakPositions.push_back(pos);
            }
            break;
        case NodeKind::ContinueStatement:
            if (loopStack_.empty()) {
                throw CompileError(
                    Diag{4005, Level::Error, "continue 语句只能在循环内使用", "", 0, 0, ""});
            }
            {
                // 【F-FINALLY】同 stop：循环内建立的 finally 无法在 continue
                // 处内联执行（着陆链复用会成环），静态可判 → 编译期致命。
                if (finallyStack_.size() > loopStack_.back().finMark) {
                    throw CompileError(Diag{
                        4005, Level::Error,
                        "try-finally 体内不能用 continue 跳到下一轮（请用标志位 + if 跳过剩余语句）",
                        "", 0, 0, ""});
                }
                const int pos = (int)code->instructions.size();
                VmInstr j;
                j.op = VM_JUMP;
                j.kind = VmInstr::ArgKind::Int;
                j.i1 = 0;
                code->instructions.push_back(j);
                loopStack_.back().continuePositions.push_back(pos);
            }
            break;
        case NodeKind::ForStatement: {
            const std::string varName = ast_->strAt(n.f[0].idx);
            const Slot rangeExpr = n.f[1];
            const uint32_t bodyList = n.f[2].tag == Slot::Tag::List ? n.f[2].idx : UINT32_MAX;
            if (code->isFunction) code->localNames.insert(varName);
            if (rangeExpr.tag == Slot::Tag::Node) {
                const NodeKind k = ast_->nodeAt(rangeExpr.idx).kind;
                if (k == NodeKind::RangeExpr) {
                    compileForRange(code, varName, rangeExpr.idx, bodyList);
                } else if (k == NodeKind::SteppedExpr) {
                    compileForStepped(code, varName, rangeExpr.idx, bodyList);
                } else {
                    compileForPlain(code, varName, rangeExpr, bodyList);
                }
            } else {
                compileForPlain(code, varName, rangeExpr, bodyList);
            }
            break;
        }
        case NodeKind::FuncDeclaration: {
            const std::string returnType = ast_->strAt(n.f[0].idx);
            (void)returnType;
            const std::string funcName = ast_->strAt(n.f[1].idx);
            std::vector<std::string> params;
            if (n.f[2].tag == Slot::Tag::List) {
                for (const Slot& p : ast_->listAt(n.f[2].idx)) {
                    if (p.tag == Slot::Tag::Str) params.push_back(ast_->strAt(p.idx));
                }
            }
            const uint32_t bodyList = n.f[3].tag == Slot::Tag::List ? n.f[3].idx : UINT32_MAX;
            CaptureInfo info;
            auto capIt = captures_.find(nodeId);
            if (capIt != captures_.end()) info = capIt->second;
            int envSlot = -1;
            const bool bodyNull = n.f[3].tag == Slot::Tag::Null;
            const int constIdx = compileFuncValue(code, funcName, params,
                                                  bodyList == UINT32_MAX ? ast_->list({}) : bodyList,
                                                  info.captured, info.nested, false,
                                                  &envSlot, bodyNull);
            if (info.nested) {
                VmInstr mc;
                mc.op = VM_MAKE_CLOSURE;
                mc.kind = VmInstr::ArgKind::IntPair;
                mc.i1 = constIdx;
                mc.i2 = envSlot;
                code->instructions.push_back(mc);
                const int varIdx = varOperand(code, funcName, true);
                VmInstr st;
                st.op = VM_STORE_VAR;
                st.kind = VmInstr::ArgKind::Int;
                st.i1 = varIdx;
                code->instructions.push_back(st);
                frames_.back().funcs.insert(funcName);
                frames_.back().declared.insert(funcName);
            } else {
                VmInstr push;
                push.op = VM_PUSH_CONST;
                push.kind = VmInstr::ArgKind::Int;
                push.i1 = constIdx;
                code->instructions.push_back(push);
                const int varIdx = varOperand(code, funcName, true);
                VmInstr st;
                st.op = VM_STORE_VAR;
                st.kind = VmInstr::ArgKind::Int;
                st.i1 = varIdx;
                code->instructions.push_back(st);
            }
            break;
        }
        case NodeKind::TypedFuncDeclaration: {
            const std::string funcName = ast_->strAt(n.f[1].idx);
            std::vector<std::string> params;
            if (n.f[3].tag == Slot::Tag::List) {
                for (const Slot& p : ast_->listAt(n.f[3].idx)) {
                    if (p.tag == Slot::Tag::Str) params.push_back(ast_->strAt(p.idx));
                }
            }
            VmCode::NativeFuncSig sig;
            sig.ret = nativeTypeFromKeyword(ast_->strAt(n.f[0].idx));
            if (n.f[2].tag == Slot::Tag::List) {
                for (const Slot& ts : ast_->listAt(n.f[2].idx)) {
                    if (ts.tag == Slot::Tag::Str) {
                        sig.params.push_back(nativeTypeFromKeyword(ast_->strAt(ts.idx)));
                    }
                }
            }
            const uint32_t bodyList = n.f[5].tag == Slot::Tag::List ? n.f[5].idx : UINT32_MAX;
            CaptureInfo info;
            auto capIt = captures_.find(nodeId);
            if (capIt != captures_.end()) info = capIt->second;
            int envSlot = -1;
            const bool bodyNull = n.f[5].tag == Slot::Tag::Null;
            const int constIdx = compileFuncValue(code, funcName, params,
                                                  bodyList == UINT32_MAX ? ast_->list({}) : bodyList,
                                                  info.captured, info.nested, false,
                                                  &envSlot, bodyNull);
            code->nativeFuncs[funcName] = sig;
            if (constIdx >= 0 && constIdx < (int)code->constants.size() &&
                code->constants[constIdx].code) {
                VmCode* fc = code->constants[constIdx].code.get();
                fc->nativeFuncs[funcName] = sig;
                for (size_t k = 0; k < params.size() && k < sig.params.size(); k++) {
                    fc->nativeVarTypes[params[k]] = sig.params[k];
                }
            }
            if (info.nested) {
                VmInstr mc;
                mc.op = VM_MAKE_CLOSURE;
                mc.kind = VmInstr::ArgKind::IntPair;
                mc.i1 = constIdx;
                mc.i2 = envSlot;
                code->instructions.push_back(mc);
                const int varIdx = varOperand(code, funcName, true);
                VmInstr st;
                st.op = VM_STORE_VAR;
                st.kind = VmInstr::ArgKind::Int;
                st.i1 = varIdx;
                code->instructions.push_back(st);
                frames_.back().funcs.insert(funcName);
                frames_.back().declared.insert(funcName);
            } else {
                VmInstr push;
                push.op = VM_PUSH_CONST;
                push.kind = VmInstr::ArgKind::Int;
                push.i1 = constIdx;
                code->instructions.push_back(push);
                const int varIdx = varOperand(code, funcName, true);
                VmInstr st;
                st.op = VM_STORE_VAR;
                st.kind = VmInstr::ArgKind::Int;
                st.i1 = varIdx;
                code->instructions.push_back(st);
            }
            break;
        }
        case NodeKind::LambdaExpr: {
            lambdaCounter_++;
            const std::string lamName = "__lambda_" + std::to_string(lambdaCounter_);
            std::vector<std::string> params;
            if (n.f[0].tag == Slot::Tag::List) {
                for (const Slot& p : ast_->listAt(n.f[0].idx)) {
                    if (p.tag == Slot::Tag::Str) params.push_back(ast_->strAt(p.idx));
                }
            }
            const uint32_t ret = mk(NodeKind::ReturnStatement, {n.f[1]});
            const uint32_t bodyList = ast_->list({Slot::ofNode(ret)});
            CaptureInfo info;
            auto capIt = captures_.find(nodeId);
            if (capIt != captures_.end()) info = capIt->second;
            int envSlot = -1;
            const int constIdx = compileFuncValue(code, lamName, params, bodyList,
                                                  info.captured, info.nested, false,
                                                  &envSlot);
            VmInstr mc;
            mc.op = VM_MAKE_CLOSURE;
            mc.kind = VmInstr::ArgKind::IntPair;
            mc.i1 = constIdx;
            mc.i2 = envSlot;
            code->instructions.push_back(mc);
            break;
        }
        case NodeKind::TryFinallyStatement:
            compileTryFinally(nodeId, code);
            break;
        case NodeKind::TryStatement: {
            const int catchPos = emitTryPush(code);
            if (n.f[0].tag == Slot::Tag::List) {
                compileList(n.f[0].idx, code);
            } else if (n.f[0].tag == Slot::Tag::Null) {
                VmInstr push;
                push.op = VM_PUSH_CONST;
                push.kind = VmInstr::ArgKind::None;
                code->instructions.push_back(push);
            }
            code->instructions.push_back(noArg(VM_TRY_POP));
            const int endPos = (int)code->instructions.size();
            {
                VmInstr j;
                j.op = VM_JUMP;
                j.kind = VmInstr::ArgKind::Int;
                j.i1 = 0;
                code->instructions.push_back(j);
            }
            code->instructions[catchPos].i1 = (int)code->instructions.size();
            if (n.f[1].tag == Slot::Tag::Str) {
                const std::string catchVar = ast_->strAt(n.f[1].idx);
                const int varIdx = varOperand(code, catchVar, true);
                VmInstr cb;
                cb.op = VM_CATCH_BIND;
                cb.kind = VmInstr::ArgKind::Int;
                cb.i1 = varIdx;
                code->instructions.push_back(cb);
            }
            if (n.f[2].tag == Slot::Tag::List) {
                compileList(n.f[2].idx, code);
            } else if (n.f[2].tag == Slot::Tag::Null) {
                // Python：catch_body=None → _compile_node(None) → PUSH_CONST None
                VmInstr push;
                push.op = VM_PUSH_CONST;
                push.kind = VmInstr::ArgKind::None;
                code->instructions.push_back(push);
            }
            code->instructions.push_back(noArg(VM_NOP));
            code->instructions[endPos].i1 = (int)code->instructions.size() - 1;
            break;
        }
        case NodeKind::ThrowStatement:
            compileValueSlot(n.f[0], code);
            code->instructions.push_back(noArg(VM_THROW));
            break;
        case NodeKind::ReturnStatement:
            if (n.f[0].tag == Slot::Tag::Node) {
                compileNode(n.f[0].idx, code);
            } else if (n.f[0].tag == Slot::Tag::Null) {
                // Python：`return;` → _compile_node(None) → PUSH_CONST None
                VmInstr push;
                push.op = VM_PUSH_CONST;
                push.kind = VmInstr::ArgKind::None;
                code->instructions.push_back(push);
            }
            if (!finallyStack_.empty()) {
                // 【F-FINALLY】return 漏斗：返回值先落隐藏槽，展开途中所有
                // finally（由内向外），再带着保存值返回。finally 体里的 return
                // 会覆盖这里（语义：finally 的 return 优先 —— 与 Java/C# 一致）。
                fretCounter_++;
                const std::string fretName = "@fret_" + std::to_string(fretCounter_);
                {
                    const int varIdx = varOperand(code, fretName, true);
                    VmInstr st;
                    st.op = VM_STORE_VAR;
                    st.kind = VmInstr::ArgKind::Int;
                    st.i1 = varIdx;
                    code->instructions.push_back(st);
                }
                emitFinallyForExit(code, 0);
                compileNode(mk(NodeKind::Identifier, {strSlot(fretName)}), code);
            }
            code->instructions.push_back(noArg(VM_RETURN));
            break;
        case NodeKind::RequireStatement: {
            const std::string libName = ast_->strAt(n.f[0].idx);
            std::string tempName = libName;
            while (!tempName.empty() && tempName.front() == '"') tempName.erase(0, 1);
            while (!tempName.empty() && tempName.back() == '"') tempName.pop_back();
            std::replace(tempName.begin(), tempName.end(), '\\', '/');
            const size_t slash = tempName.find_last_of('/');
            if (slash != std::string::npos) tempName = tempName.substr(slash + 1);
            const size_t dot = tempName.find('.');
            if (dot != std::string::npos) tempName = tempName.substr(0, dot);
            const std::string moduleName = tempName;
            {
                VmInstr rq;
                rq.op = VM_REQUIRE;
                rq.kind = VmInstr::ArgKind::Str;
                rq.s = libName;
                code->instructions.push_back(rq);
            }
            const int varIdx = varOperand(code, moduleName, true);
            VmInstr st;
            st.op = VM_STORE_VAR;
            st.kind = VmInstr::ArgKind::Int;
            st.i1 = varIdx;
            code->instructions.push_back(st);
            break;
        }
        case NodeKind::FunctionRef: {
            const std::string funcName = ast_->strAt(n.f[0].idx);
            compileNode(mk(NodeKind::Identifier, {strSlot(funcName)}), code);
            int count = 1;
            if (n.f[1].tag == Slot::Tag::List) {
                for (const Slot& a : ast_->listAt(n.f[1].idx)) {
                    compileValueSlot(a, code);
                    count++;
                }
            }
            VmInstr ins;
            ins.op = VM_MAKE_ARRAY;
            ins.kind = VmInstr::ArgKind::Int;
            ins.i1 = count;
            code->instructions.push_back(ins);
            break;
        }
        default:
            break;
    }
}

Slot BytecodeCompiler::strListSlot(const std::vector<std::string>& items) {
    std::vector<Slot> v;
    for (const std::string& s : items) v.push_back(strSlot(s));
    return Slot::ofList(ast_->list(std::move(v)));
}

uint32_t BytecodeCompiler::rewriteThisNode(uint32_t nodeId, const std::string& thisVar) {
    const Node n = ast_->nodeAt(nodeId);  // 值拷贝（add 可能扩容）
    if (n.kind == NodeKind::Identifier && n.f[0].tag == Slot::Tag::Str &&
        ast_->strAt(n.f[0].idx) == "this") {
        return mk(NodeKind::Identifier, {strSlot(thisVar)});
    }
    const uint32_t out = ast_->add(n.kind, n.line);
    for (uint32_t i = 0; i < n.nfields; i++) {
        Slot s = n.f[i];
        if (s.tag == Slot::Tag::Node) {
            s = Slot::ofNode(rewriteThisNode(s.idx, thisVar));
        } else if (s.tag == Slot::Tag::List) {
            s = Slot::ofList(rewriteThisList(s.idx, thisVar));
        }
        ast_->set(out, i, s);
    }
    return out;
}

uint32_t BytecodeCompiler::rewriteThisList(uint32_t listId, const std::string& thisVar) {
    std::vector<Slot> out;
    for (const Slot& s : ast_->listAt(listId)) {
        if (s.tag == Slot::Tag::Node) {
            out.push_back(Slot::ofNode(rewriteThisNode(s.idx, thisVar)));
        } else if (s.tag == Slot::Tag::List) {
            out.push_back(Slot::ofList(rewriteThisList(s.idx, thisVar)));
        } else {
            out.push_back(s);
        }
    }
    return ast_->list(std::move(out));
}

BytecodeCompiler::CaptureInfo BytecodeCompiler::analyzeClassFunc(
    const std::string& mangled, const std::vector<std::string>& params,
    uint32_t bodyListId) {
    const uint32_t synth = mk(NodeKind::FuncDeclaration,
                              {strSlot("any_t"), strSlot(mangled), strListSlot(params),
                               Slot::ofList(bodyListId)});
    const uint32_t synthRoot =
        mk(NodeKind::Start, {Slot::ofList(ast_->list({Slot::ofNode(synth)}))});
    auto saved = std::move(captures_);
    captures_.clear();
    analyzeCaptures(synthRoot);
    auto temp = std::move(captures_);
    captures_ = std::move(saved);
    for (auto& kv : temp) captures_[kv.first] = std::move(kv.second);
    auto it = captures_.find(synth);
    return it != captures_.end() ? it->second : CaptureInfo{};
}

void BytecodeCompiler::compileClassDeclaration(uint32_t nodeId, VmCode* code) {
    const Node n = ast_->nodeAt(nodeId);
    const std::string cname = ast_->strAt(n.f[0].idx);
    if (classes_.count(cname)) {
        throw CompileError(Diag{4005, Level::Error, "类 '" + cname + "' 重复声明", "", 0, 0, ""});
    }
    struct FieldDef {
        std::string name;
        Slot init;
    };
    std::vector<FieldDef> fields;
    std::vector<std::string> fieldNames;
    struct MethodDef {
        std::vector<std::string> params;
        uint32_t bodyList = UINT32_MAX;
    };
    std::unordered_map<std::string, MethodDef> methods;
    std::vector<std::string> methodOrder;

    if (n.f[1].tag == Slot::Tag::List) {
        for (const Slot& ms : ast_->listAt(n.f[1].idx)) {
            if (ms.tag != Slot::Tag::Node) continue;
            const Node m = ast_->nodeAt(ms.idx);
            if (m.kind == NodeKind::Field) {
                const std::string fname = ast_->strAt(m.f[0].idx);
                if (std::find(fieldNames.begin(), fieldNames.end(), fname) !=
                        fieldNames.end() ||
                    methods.count(fname)) {
                    throw CompileError(Diag{4005, Level::Error,
                                            "类 '" + cname + "' 的成员 '" + fname +
                                                "' 重复声明",
                                            "", 0, 0, ""});
                }
                fields.push_back({fname, m.f[1]});
                fieldNames.push_back(fname);
            } else if (m.kind == NodeKind::Method) {
                const std::string mname = ast_->strAt(m.f[1].idx);
                if (methods.count(mname) ||
                    std::find(fieldNames.begin(), fieldNames.end(), mname) !=
                        fieldNames.end()) {
                    throw CompileError(Diag{4005, Level::Error,
                                            "类 '" + cname + "' 的成员 '" + mname +
                                                "' 重复声明",
                                            "", 0, 0, ""});
                }
                MethodDef md;
                if (m.f[2].tag == Slot::Tag::List) {
                    for (const Slot& ps : ast_->listAt(m.f[2].idx)) {
                        if (ps.tag == Slot::Tag::Str) md.params.push_back(ast_->strAt(ps.idx));
                    }
                }
                if (m.f[3].tag == Slot::Tag::List) md.bodyList = m.f[3].idx;
                methods[mname] = std::move(md);
                methodOrder.push_back(mname);
            }
        }
    }

    const std::string ctorName = cname + "__ctor";
    {
        std::vector<std::string> cands = {ctorName};
        for (const std::string& mn : methodOrder) cands.push_back(cname + "__" + mn);
        for (const std::string& cand : cands) {
            if (code->funcIndex.count(cand)) {
                throw CompileError(Diag{4005, Level::Error,
                                        "类 '" + cname + "' 的内部名 '" + cand +
                                            "' 与既有函数冲突（类名/方法名组合撞上了用户函数名）",
                                        "", 0, 0, ""});
            }
        }
    }

    ClassInfo info;
    info.cid = (int)classes_.size();
    info.fields = fieldNames;
    classes_[cname] = info;
    objClassOrder_.push_back(cname);

    // ---- ctor ----
    objThisCounter_++;
    const std::string ctorThis = "__qot_this_" + std::to_string(objThisCounter_);
    std::vector<Slot> ctorBody;
    {
        const uint32_t newCall = mk(
            NodeKind::FunctionCall,
            {strSlot("__obj_new"), argsSlot({Slot::ofNode(mk(NodeKind::Literal,
                                                            {Slot::ofInt(info.cid)}))})});
        ctorBody.push_back(Slot::ofNode(mk(NodeKind::VarDeclaration,
                                           {strSlot(ctorThis), Slot::ofNode(newCall)})));
    }
    for (const FieldDef& fd : fields) {
        objFieldId(fd.name);
        const uint32_t thisId = mk(NodeKind::Identifier, {strSlot(ctorThis)});
        const Slot init = fd.init.tag == Slot::Tag::Node
                              ? fd.init
                              : Slot::ofNode(mk(NodeKind::Literal, {Slot::null()}));
        ctorBody.push_back(Slot::ofNode(
            mk(NodeKind::FieldAssignment, {Slot::ofNode(thisId), strSlot(fd.name), init})));
    }
    std::vector<std::string> initParams;
    {
        auto it = methods.find("init");
        if (it != methods.end()) {
            initParams = it->second.params;
            if (it->second.bodyList != UINT32_MAX) {
                const uint32_t rewritten = rewriteThisList(it->second.bodyList, ctorThis);
                for (const Slot& s : ast_->listAt(rewritten)) ctorBody.push_back(s);
            }
        }
    }
    ctorBody.push_back(Slot::ofNode(mk(
        NodeKind::ReturnStatement,
        {Slot::ofNode(mk(NodeKind::Identifier, {strSlot(ctorThis)}))})));
    const uint32_t ctorBodyList = ast_->list(ctorBody);
    const CaptureInfo ctorCaps = analyzeClassFunc(ctorName, initParams, ctorBodyList);
    const int ctorConst = compileFuncValue(code, ctorName, initParams, ctorBodyList,
                                           ctorCaps.captured, false);
    {
        VmInstr push;
        push.op = VM_PUSH_CONST;
        push.kind = VmInstr::ArgKind::Int;
        push.i1 = ctorConst;
        code->instructions.push_back(push);
        VmInstr st;
        st.op = VM_STORE_VAR;
        st.kind = VmInstr::ArgKind::Int;
        st.i1 = varOperand(code, ctorName, true);
        code->instructions.push_back(st);
    }

    // ---- 方法 ----
    for (const std::string& mname : methodOrder) {
        if (mname == "init") continue;
        const MethodDef& md = methods[mname];
        const std::string mangled = cname + "__" + mname;
        classes_[cname].methods[mname] = mangled;
        objMethodId(mname);
        objThisCounter_++;
        const std::string methThis = "__qot_this_" + std::to_string(objThisCounter_);
        std::vector<std::string> mparams;
        mparams.push_back(methThis);
        for (const std::string& p : md.params) mparams.push_back(p);
        uint32_t mbodyList = UINT32_MAX;
        if (md.bodyList != UINT32_MAX) mbodyList = rewriteThisList(md.bodyList, methThis);
        if (mbodyList == UINT32_MAX) mbodyList = ast_->list({});
        const CaptureInfo mcaps = analyzeClassFunc(mangled, mparams, mbodyList);
        const int constIdx = compileFuncValue(code, mangled, mparams, mbodyList,
                                              mcaps.captured, false, true);
        VmInstr push;
        push.op = VM_PUSH_CONST;
        push.kind = VmInstr::ArgKind::Int;
        push.i1 = constIdx;
        code->instructions.push_back(push);
        VmInstr st;
        st.op = VM_STORE_VAR;
        st.kind = VmInstr::ArgKind::Int;
        st.i1 = varOperand(code, mangled, true);
        code->instructions.push_back(st);
    }
}

}  // namespace qotc
