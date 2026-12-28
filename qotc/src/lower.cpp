// 字节码 → LIR 降级（lir_lower.py 的逐条复刻）。
//
// 纪律：模拟栈模型与 Python 完全一致（PUSH 槽引用、运算分配临时槽、
// STORE 搬槽、跳转目标 = LIR 下标）；汇合点栈快照不一致 → CompileError。
#include "qotc/lower.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "qotc/builtins.h"

namespace qotc {

namespace {

[[noreturn]] void lowerFail(const std::string& msg) {
    throw CompileError(Diag{4005, Level::Error, msg, "", 0, 0, ""});
}

LirConstVal fromVmConst(const VmConst& c) {
    LirConstVal v;
    switch (c.kind) {
        case VmConst::Kind::None: v.kind = LirConstVal::Kind::None; break;
        case VmConst::Kind::Bool:
            v.kind = LirConstVal::Kind::Bool;
            v.b = c.b;
            break;
        case VmConst::Kind::Int:
            v.kind = LirConstVal::Kind::Int;
            v.i = c.i;
            break;
        case VmConst::Kind::Double:
            v.kind = LirConstVal::Kind::Float;
            v.f = c.d;
            break;
        case VmConst::Kind::String:
            v.kind = LirConstVal::Kind::Str;
            v.s = c.s;
            break;
        case VmConst::Kind::Bytes:
            v.kind = LirConstVal::Kind::Bytes;
            v.s = c.s;
            break;
        case VmConst::Kind::Code:
            v.kind = LirConstVal::Kind::Code;
            v.code = c.code.get();
            break;
    }
    return v;
}

// lir_lower._const_key 的等价：数值统一按 double（int/float 合并），
// 字符串按值，函数块按身份。
std::string constKey(const LirConstVal& v) {
    switch (v.kind) {
        case LirConstVal::Kind::Bool: return v.b ? "b1" : "b0";
        case LirConstVal::Kind::Int:
        case LirConstVal::Kind::Float: {
            const double d = v.kind == LirConstVal::Kind::Int ? (double)v.i : v.f;
            uint64_t bits = 0;
            std::memcpy(&bits, &d, 8);
            return "n" + std::to_string(bits);
        }
        case LirConstVal::Kind::Str: return "s" + v.s;
        case LirConstVal::Kind::Bytes: return "y" + v.s;
        case LirConstVal::Kind::Code:
            return "c" + std::to_string((uintptr_t)v.code);
        case LirConstVal::Kind::None: return "none";
    }
    return "?";
}

class BlockLower {
  public:
    BlockLower(VmCode* code, std::string name, std::string kind,
               const std::unordered_set<std::string>& builtins)
        : code_(code), builtins_(builtins) {
        ir_.name = std::move(name);
        ir_.kind = std::move(kind);
        pool_.reserve(code_->constants.size());
        for (const VmConst& c : code_->constants) pool_.push_back(fromVmConst(c));
        nBase_ = (int)code_->varNames.size();
        tmp_ = nBase_;
        ir_.n_slots_v = nBase_;
    }

    void lower() {
        const size_t n = code_->instructions.size();
        for (size_t pc = 0; pc < n; pc++) {
            b2l_[(int)pc] = (int)ir_.instrs.size();
            auto it = snapshots_.find((int)pc);
            if (it != snapshots_.end() && pc != 0) {
                if (it->second != stack_) {
                    lowerFail("pc" + std::to_string(pc) + " 汇合点栈不一致（非结构化字节码）");
                }
                it->second = stack_;
            }
            one(code_->instructions[pc], (int)pc);
        }
        if (ir_.instrs.empty() ||
            (ir_.instrs.back().op != LIR_RET_V && ir_.instrs.back().op != LIR_RET_F &&
             ir_.instrs.back().op != LIR_STOP)) {
            if (ir_.kind == "user") {
                const int t = allocTmp();
                LirInstr cv(LIR_CONST_VAL);
                cv.dst = t;
                cv.a = -1;
                ir_.emit(cv);
                LirInstr ret(LIR_RET_V);
                ret.a = t;
                ir_.emit(ret);
            } else {
                ir_.emit(LirInstr(LIR_STOP));
            }
        }
        // 【F-JUMPEND】末尾兜底之后，最后一条指令必然是 RET/STOP —— 记住它的
        // LIR 下标，供「跳到字节码流末尾」的挂起跳转回填。
        endLir_ = (int)ir_.instrs.size() - 1;
    }

    // 【F-JUMPEND】跳到「字节码流末尾」（target_pc == 指令条数）是结构化字节码
    // 的合法形态：if 链 / loop 的 break 落在函数体最后一条语句时，收尾跳转的
    // 目标正是「没有下一条指令」。旧实现把它当越界直接报错 —— 于是
    // `func f(n) { if (a) { return 1; } else { return 2; } }` 这类**函数体以
    // if 结尾**的写法在 AOT/LIR 链上编译失败（Python 链 lir_lower 同源同病）。
    // 语义上跳到流末尾 = 落进函数尾（user = 返回 null 的 RET，main = STOP），
    // 因此回填到 endLir_ 即可；栈快照不受影响（末尾不压值）。
    void resolvePending() {
        const int endPc = (int)code_->instructions.size();
        for (const auto& p : pending_) {
            auto it = b2l_.find(p.second);
            if (it != b2l_.end()) {
                ir_.instrs[(size_t)p.first].target = it->second;
                continue;
            }
            if (p.second >= endPc && endLir_ >= 0) {
                ir_.instrs[(size_t)p.first].target = endLir_;
                continue;
            }
            lowerFail("跳转目标 pc" + std::to_string(p.second) + " 未落到任何指令（pc 越界？）");
        }
        pending_.clear();
    }

    const std::vector<LirConstVal>& pool() const { return pool_; }
    LirFunction takeIr() { return std::move(ir_); }

  private:
    int allocTmp() {
        const int s = tmp_++;
        if (s >= ir_.n_slots_v) ir_.n_slots_v = s + 1;
        return s;
    }

    int32_t push(int32_t slot) {
        stack_.push_back(slot);
        return slot;
    }

    int32_t pop() {
        if (stack_.empty()) lowerFail("栈下溢：字节码与栈模型不一致");
        const int32_t v = stack_.back();
        stack_.pop_back();
        return v;
    }

    int32_t jumpTarget(int targetPc) {
        auto it = b2l_.find(targetPc);
        if (it != b2l_.end()) return it->second;
        pending_.emplace_back((int)ir_.instrs.size(), targetPc);
        snapshots_.emplace(targetPc, stack_);
        return -1;
    }

    int internPool(const LirConstVal& v) {
        const std::string k = constKey(v);
        for (size_t i = 0; i < pool_.size(); i++) {
            if (constKey(pool_[i]) == k) return (int)i;
        }
        pool_.push_back(v);
        return (int)pool_.size() - 1;
    }

    void emitConstVal(int dst, int a) {
        LirInstr i(LIR_CONST_VAL);
        i.dst = dst;
        i.a = a;
        ir_.emit(i);
    }

    void one(const VmInstr& ins, int pc);

    VmCode* code_;
    const std::unordered_set<std::string>& builtins_;
    LirFunction ir_;
    std::vector<int32_t> stack_;
    std::unordered_map<int, std::vector<int32_t>> snapshots_;
    std::map<int, int> b2l_;
    std::vector<std::pair<int, int>> pending_;
    std::vector<LirConstVal> pool_;
    int nBase_ = 0;
    int tmp_ = 0;
    int endLir_ = -1;  // 【F-JUMPEND】末尾 epilogue 的 LIR 下标
};

void BlockLower::one(const VmInstr& ins, int pc) {
    (void)pc;
    const uint8_t op = ins.op;

    if (op == VM_NOP || op == VM_POP || op == VM_POP_STMT) {
        if ((op == VM_POP || op == VM_POP_STMT) && !stack_.empty()) stack_.pop_back();
        return;
    }

    if (op == VM_PUSH_CONST) {
        const int dst = allocTmp();
        if (ins.kind == VmInstr::ArgKind::None) {
            emitConstVal(dst, -1);
        } else if (ins.kind == VmInstr::ArgKind::Int && ins.i1 == VM_NULL_MAGIC) {
            emitConstVal(dst, -1);
        } else if (ins.kind == VmInstr::ArgKind::Int && ins.i1 >= 0 &&
                   ins.i1 < (int)pool_.size()) {
            emitConstVal(dst, ins.i1);
        } else if (ins.kind == VmInstr::ArgKind::Int) {
            LirConstVal v;
            v.kind = LirConstVal::Kind::Int;
            v.i = ins.i1;
            emitConstVal(dst, internPool(v));
        } else if (ins.kind == VmInstr::ArgKind::Str) {
            LirConstVal v;
            v.kind = LirConstVal::Kind::Str;
            v.s = ins.s;
            emitConstVal(dst, internPool(v));
        } else {
            emitConstVal(dst, -1);
        }
        push(dst);
        return;
    }

    if (op == VM_PUSH_VAR) {
        push(ins.i1);
        return;
    }

    if (op == VM_STORE_VAR || op == VM_STORE_CONST) {
        const int32_t v = pop();
        LirInstr i(LIR_MOV_V);
        i.dst = ins.i1;
        i.a = v;
        ir_.emit(i);
        return;
    }

    if (op == VM_BINARY_OP) {
        const int32_t b = pop();
        const int32_t a = pop();
        const int dst = allocTmp();
        LirInstr i(LIR_ARITH_GEN);
        i.dst = dst;
        i.a = a;
        i.b = b;
        i.pred = ins.i1;
        ir_.emit(i);
        push(dst);
        return;
    }

    if (op == VM_UNARY_OP) {
        const int32_t a = pop();
        const int dst = allocTmp();
        LirInstr i(LIR_UNARY_GEN);
        i.dst = dst;
        i.a = a;
        i.pred = ins.i1;
        ir_.emit(i);
        push(dst);
        return;
    }

    if (op == VM_JUMP) {
        LirInstr i(LIR_JMP);
        i.target = jumpTarget(ins.i1);
        ir_.emit(i);
        return;
    }

    if (op == VM_JUMP_IF_FALSE || op == VM_JUMP_IF_TRUE) {
        const int32_t c = pop();
        LirInstr i(op == VM_JUMP_IF_FALSE ? LIR_BR_IF_NOT : LIR_BR_IF);
        i.a = c;
        i.target = jumpTarget(ins.i1);
        ir_.emit(i);
        return;
    }

    if (op == VM_CALL) {
        const int funcIdx = ins.i1;
        const int argc = ins.i2;
        std::vector<int32_t> args;
        for (int k = 0; k < argc; k++) args.push_back(pop());
        std::reverse(args.begin(), args.end());
        const int dst = allocTmp();
        const std::string name =
            (funcIdx >= 0 && funcIdx < (int)code_->funcNames.size()) ? code_->funcNames[(size_t)funcIdx]
                                                                     : std::string();
        LirInstr i(builtins_.count(name) ? LIR_CALL_BUILTIN : LIR_CALL_USER);
        i.dst = dst;
        if (i.op == LIR_CALL_BUILTIN) {
            i.name_idx = funcIdx;
        } else {
            i.func_idx = funcIdx;
        }
        i.argc = argc;
        i.args = args;
        ir_.emit(i);
        push(dst);
        return;
    }

    if (op == VM_CALL_STATIC) {
        const int funcIdx = ins.i1;
        const int argc = ins.i2;
        std::vector<int32_t> args;
        for (int k = 0; k < argc; k++) args.push_back(pop());
        std::reverse(args.begin(), args.end());
        const int dst = allocTmp();
        LirInstr i(LIR_CALL_MODULE);
        i.dst = dst;
        i.name_idx = funcIdx;
        i.argc = argc;
        i.args = args;
        ir_.emit(i);
        push(dst);
        return;
    }

    if (op == VM_CALL_METHOD) lowerFail("CALL_METHOD(31) 在现编译器中不发射");

    if (op == VM_RETURN) {
        int32_t v;
        if (!stack_.empty()) {
            v = pop();
        } else {
            v = allocTmp();
            emitConstVal(v, -1);
        }
        LirInstr i(LIR_RET_V);
        i.a = v;
        ir_.emit(i);
        return;
    }

    if (op == VM_MAKE_ARRAY) {
        const int argc = ins.i1;
        std::vector<int32_t> args;
        for (int k = 0; k < argc; k++) args.push_back(pop());
        std::reverse(args.begin(), args.end());
        const int dst = allocTmp();
        LirInstr i(LIR_MAKE_ARRAY);
        i.dst = dst;
        i.argc = argc;
        i.args = args;
        ir_.emit(i);
        push(dst);
        return;
    }

    if (op == VM_MAKE_DICT) {
        const int n = ins.i1;
        std::vector<int32_t> kv;
        for (int k = 0; k < 2 * n; k++) kv.push_back(pop());
        std::reverse(kv.begin(), kv.end());
        const int dst = allocTmp();
        LirInstr i(LIR_MAKE_DICT);
        i.dst = dst;
        i.argc = n;
        i.args = kv;
        ir_.emit(i);
        push(dst);
        return;
    }

    if (op == VM_INDEX_GET) {
        const int32_t idx = pop();
        const int32_t container = pop();
        const int dst = allocTmp();
        LirInstr i(LIR_INDEX_GET);
        i.dst = dst;
        i.a = container;
        i.b = idx;
        ir_.emit(i);
        push(dst);
        return;
    }

    if (op == VM_INDEX_SET) {
        const int32_t index = pop();
        const int32_t container = pop();
        const int32_t value = pop();
        LirInstr i(LIR_INDEX_SET);
        i.a = container;
        i.b = index;
        i.c = value;
        ir_.emit(i);
        return;
    }

    if (op == VM_STOP) {
        ir_.emit(LirInstr(LIR_STOP));
        return;
    }

    if (op == VM_ENV_NEW) {
        LirInstr i(LIR_ENV_NEW);
        i.dst = ins.i1;
        i.a = ins.i2;
        ir_.emit(i);
        return;
    }

    if (op == VM_MAKE_CLOSURE) {
        const int constIdx = ins.i1;
        const int envSlot = ins.i2;
        std::string fname;
        if (constIdx >= 0 && constIdx < (int)code_->constants.size()) {
            const VmConst& c = code_->constants[(size_t)constIdx];
            if (c.kind == VmConst::Kind::Code && c.code && !c.code->funcNames.empty()) {
                fname = c.code->funcNames[0];
            }
        }
        const int fidx = code_->internFunc(fname);
        const int dst = allocTmp();
        LirInstr i(LIR_MAKE_CLOSURE);
        i.dst = dst;
        i.func_idx = fidx;
        i.a = envSlot;
        ir_.emit(i);
        push(dst);
        return;
    }

    if (op == VM_CALL_VALUE) {
        const int calleeSlot = ins.i1;
        const int argc = ins.i2;
        std::vector<int32_t> args;
        for (int k = 0; k < argc; k++) args.push_back(pop());
        std::reverse(args.begin(), args.end());
        const int dst = allocTmp();
        LirInstr i(LIR_CALL_DYNAMIC);
        i.dst = dst;
        i.a = calleeSlot;
        i.argc = argc;
        i.args = args;
        ir_.emit(i);
        push(dst);
        return;
    }

    if (op == VM_TRY_PUSH) {
        LirInstr i(LIR_TRY_PUSH);
        i.target = jumpTarget(ins.i1);
        ir_.emit(i);
        return;
    }

    if (op == VM_TRY_POP) {
        ir_.emit(LirInstr(LIR_TRY_POP));
        return;
    }

    if (op == VM_CATCH_BIND) {
        LirInstr i(LIR_THROWVAL);
        i.dst = ins.i1;
        ir_.emit(i);
        return;
    }

    if (op == VM_THROW) {
        const int32_t v = pop();
        LirInstr i(LIR_THROW);
        i.a = v;
        ir_.emit(i);
        return;
    }

    if (op == VM_BREAK) {
        LirInstr i(LIR_JMP);
        i.target = jumpTarget(ins.i1);
        ir_.emit(i);
        return;
    }

    if (op == VM_FIELD_GET) {
        const int32_t obj = pop();
        const int dst = allocTmp();
        LirInstr i(LIR_FIELD_GET);
        i.dst = dst;
        i.a = obj;
        i.pred = ins.i1;
        ir_.emit(i);
        push(dst);
        return;
    }

    if (op == VM_FIELD_SET) {
        const int32_t obj = pop();
        const int32_t value = pop();
        LirInstr i(LIR_FIELD_SET);
        i.a = obj;
        i.c = value;
        i.pred = ins.i1;
        ir_.emit(i);
        return;
    }

    if (op == VM_CALL_OMETHOD) {
        const int funcIdx = ins.i1;
        const int argc = ins.i2;
        const int mid = ins.s.empty() ? 0 : std::atoi(ins.s.c_str());
        std::vector<int32_t> args;
        for (int k = 0; k < argc; k++) args.push_back(pop());
        std::reverse(args.begin(), args.end());
        const int dst = allocTmp();
        LirInstr i(LIR_CALL_OMETHOD);
        i.dst = dst;
        i.name_idx = funcIdx;
        i.pred = mid;
        i.argc = argc;
        i.args = args;
        ir_.emit(i);
        push(dst);
        return;
    }

    if (op == VM_REQUIRE) {
        const std::string lib = ins.kind == VmInstr::ArgKind::Str ? ins.s : std::string();
        int sidx = -1;
        for (size_t k = 0; k < ir_.req_names.size(); k++) {
            if (ir_.req_names[k] == lib) {
                sidx = (int)k;
                break;
            }
        }
        if (sidx < 0) {
            ir_.req_names.push_back(lib);
            sidx = (int)ir_.req_names.size() - 1;
        }
        const int dst = allocTmp();
        LirInstr i(LIR_REQUIRE);
        i.dst = dst;
        i.str_idx = sidx;
        ir_.emit(i);
        push(dst);
        return;
    }

    lowerFail("未知字节码 op=" + std::to_string((int)op));
}

void unifyConstPool(LirProgram* prog) {
    std::vector<LirConstVal> pool = prog->main.block_pool;
    std::unordered_map<std::string, int> index;
    for (size_t i = 0; i < pool.size(); i++) index.emplace(constKey(pool[i]), (int)i);
    for (auto& kv : prog->funcs) {
        LirFunction& lf = kv.second;
        const std::vector<LirConstVal>& blk = lf.block_pool;
        for (LirInstr& ins : lf.instrs) {
            if (ins.op != LIR_CONST_VAL) continue;
            if (ins.a < 0 || ins.a >= (int)blk.size()) continue;
            const std::string k = constKey(blk[(size_t)ins.a]);
            auto it = index.find(k);
            if (it == index.end()) {
                it = index.emplace(k, (int)pool.size()).first;
                pool.push_back(blk[(size_t)ins.a]);
            }
            ins.a = it->second;
        }
    }
    prog->const_pool = pool;
}

void relabelBuiltinCalls(LirProgram* prog) {
    const std::unordered_set<std::string>& extra = aotBuiltinNames();
    if (extra.empty()) return;
    std::unordered_set<std::string> userNames;
    for (const auto& kv : prog->funcs) {
        if (!kv.second.name.empty()) userNames.insert(kv.second.name);
    }
    for (LirFunction* f : prog->allFuncsMut()) {
        for (LirInstr& i : f->instrs) {
            if (i.op != LIR_CALL_USER) continue;
            if (i.func_idx < 0 || i.func_idx >= (int)f->name_table.size()) continue;
            const std::string& nm = f->name_table[(size_t)i.func_idx];
            if (extra.count(nm) && !userNames.count(nm)) {
                i.op = LIR_CALL_BUILTIN;
                i.name_idx = i.func_idx;
            }
        }
    }
}

void lowerVmCode(VmCode* code, const std::unordered_set<std::string>& builtinSet,
                 LirProgram* prog) {
    const bool isMain = !code->isFunction;
    std::string name;
    if (!isMain && !code->funcNames.empty()) name = code->funcNames[0];

    BlockLower bl(code, name, isMain ? "main" : "user", builtinSet);
    bl.lower();
    bl.resolvePending();  // 必须先生效再取走 ir（回填的是 bl 内的指令流）
    LirFunction ir = bl.takeIr();

    ir.n_bind_slots = (int)code->varNames.size();
    if (ir.n_slots_v < ir.n_bind_slots) ir.n_slots_v = ir.n_bind_slots;
    ir.name_table = code->funcNames;
    // 【可鉴符】把 VmCode 的元数据落到 LIR 槽表（按 varIndex 对齐）。
    if (!code->nativeVarTypes.empty()) {
        ir.nativeSlotTypes.assign((size_t)std::max(ir.n_slots_v, ir.n_bind_slots),
                                  NativeType::None);
        for (const auto& kv : code->nativeVarTypes) {
            if (kv.first.compare(0, 3, "@g:") == 0) continue;
            auto it = code->varIndex.find(kv.first);
            if (it == code->varIndex.end() || it->second < 0) continue;
            if ((size_t)it->second < ir.nativeSlotTypes.size()) {
                ir.nativeSlotTypes[(size_t)it->second] = kv.second;
            }
        }
    }
    if (!isMain) {
        auto fs = code->nativeFuncs.find(name);
        if (fs != code->nativeFuncs.end()) {
            ir.nativeReturn = fs->second.ret;
            ir.nativeParamTypes = fs->second.params;
        }
    }
    if (!code->captured.empty()) {
        ir.cap_names = code->captured;
        ir.cap_env_idx = code->capEnvIdx;
    }
    if (code->cloForm) ir.clo_form = true;
    if (isMain && code->hasObjMeta) {
        prog->hasObjMeta = true;
        LirObjMeta m;
        for (const VmObjClass& c : code->objmeta.classes) {
            LirObjClass lc;
            lc.name = c.name;
            lc.fields = c.fields;
            lc.methods = c.methods;
            m.classes.push_back(std::move(lc));
        }
        m.fieldIds = code->objmeta.fieldIds;
        m.methodIds = code->objmeta.methodIds;
        m.fieldOrder = code->objmeta.fieldOrder;
        m.methodOrder = code->objmeta.methodOrder;
        m.nfields = code->objmeta.nfields;
        m.nmethods = code->objmeta.nmethods;
        prog->objmeta = std::move(m);
    }
    ir.block_pool = bl.pool();

    if (isMain) {
        prog->main = std::move(ir);
    } else {
        prog->funcs[(int)prog->funcs.size()] = std::move(ir);
    }

    for (const VmConst& c : code->constants) {
        if (c.kind == VmConst::Kind::Code && c.code) {
            lowerVmCode(c.code.get(), builtinSet, prog);
        }
    }
}

}  // namespace

// 【可鉴符】把可鉴符槽类型沿 MOV/ARITH 传播到临时槽。
// 只传「定义槽」且只在同一类型内传播；遇多类型冲突降级为 None（回退动态）。
// reseed=true 时丢弃可能已被 pass 改号的旧槽表，只用稳定的 nativeParamTypes
// 作种子重算（Cgen 构造前调用）。
static void propagateNativeTypesImpl(LirProgram* prog, bool reseed) {
    for (LirFunction* f : prog->allFuncsMut()) {
        const bool hasSeeds = !f->nativeParamTypes.empty() ||
                              f->nativeReturn != NativeType::None ||
                              !prog->globalNativeTypes.empty();
        if (!reseed && f->nativeSlotTypes.empty() && !hasSeeds) continue;
        const size_t n = (size_t)std::max(f->n_slots_v, f->n_bind_slots);
        if (n == 0) continue;
        std::vector<NativeType> ty(n, NativeType::None);
        if (!reseed) {
            for (size_t k = 0; k < n && k < f->nativeSlotTypes.size(); k++) {
                ty[k] = f->nativeSlotTypes[k];
            }
        }
        // 形参类型是稳定的（不随 pass 改号），始终以它为准。
        for (size_t k = 0; k < f->nativeParamTypes.size() && k < n; k++) {
            ty[k] = f->nativeParamTypes[k];
        }
        auto typeOf = [&](int32_t s) -> NativeType {
            if (s >= 0 && (((uint32_t)s) & LIR_GLOBAL_BIT)) {
                const int g = (int)(((uint32_t)s) & ~LIR_GLOBAL_BIT);
                if ((size_t)g < prog->globalNativeTypes.size())
                    return prog->globalNativeTypes[(size_t)g];
                return NativeType::None;
            }
            if (s >= 0 && (size_t)s < ty.size()) return ty[(size_t)s];
            return NativeType::None;
        };
        bool changed = true;
        int iter = 0;
        while (changed && iter++ < 8) {
            changed = false;
            for (const LirInstr& in : f->instrs) {
                auto setType = [&](int32_t s, NativeType t) {
                    if (t == NativeType::None || s < 0 || ((uint32_t)s & LIR_GLOBAL_BIT)) return;
                    if ((size_t)s >= ty.size() || ty[(size_t)s] == t) return;
                    ty[(size_t)s] = t;
                    changed = true;
                };
                if (in.op == LIR_MOV_V) {
                    NativeType want = typeOf(in.a);
                    if (want != NativeType::None) {
                        setType(in.dst, want);
                    } else {
                        // 反向：typed 目标 ← 未标注临时（如常量槽），临时也必须 typed。
                        setType(in.a, typeOf(in.dst));
                    }
                } else if (in.op == LIR_ARITH_GEN) {
                    // 只有算术子码（+ - * / % ^）才把操作数类型传给 dst。
                    // 比较子码（7..14）的结果是 boolean —— 早先把 dst 也标成
                    // i64，裸档就会把 `a < b` 物化成一个整数（output 打 1 而不是
                    // true），三档从此分裂。
                    if (in.pred >= 1 && in.pred <= 6) {
                        const NativeType ta = typeOf(in.a), tb = typeOf(in.b);
                        if (ta == tb && (isNativeInteger(ta) || isNativeFloat(ta))) {
                            setType(in.dst, ta);
                        }
                    }
                } else if (in.op == LIR_CALL_USER) {
                    // typed 函数返回值直接给 dst 定性（不依赖调用点槽号）。
                    if (in.func_idx >= 0 && in.func_idx < (int)f->name_table.size()) {
                        const LirFunction* callee =
                            prog->findFunc(f->name_table[(size_t)in.func_idx]);
                        if (callee != nullptr) setType(in.dst, callee->nativeReturn);
                    }
                } else if (in.op == LIR_CALL_BUILTIN) {
                    // typed builtins：所有实参同型整数 → dst 也是该型，且把
                    // 未标注的常量实参槽一并定性（bit_*/int_div/int_mod）。
                    static const char* const kTypedIntBuiltins[] = {
                        "bit_and", "bit_or", "bit_xor", "bit_not", "bit_shl", "bit_shr",
                        "int_div", "int_mod"};
                    const std::string bn = (in.name_idx >= 0 &&
                        in.name_idx < (int)f->name_table.size())
                            ? f->name_table[(size_t)in.name_idx] : std::string();
                    bool isTB = false;
                    for (const char* b : kTypedIntBuiltins) if (bn == b) { isTB = true; break; }
                    if (isTB) {
                        NativeType want = NativeType::None;
                        for (int32_t arg : in.args) {
                            NativeType at = typeOf(arg);
                            if (at == NativeType::None) continue;
                            if (!isNativeInteger(at)) { want = NativeType::None; break; }
                            if (want == NativeType::None) want = at;
                            else if (want != at) { want = NativeType::None; break; }
                        }
                        if (want == NativeType::None) want = typeOf(in.dst);
                        if (isNativeInteger(want)) {
                            setType(in.dst, want);
                            for (int32_t arg : in.args) setType(arg, want);
                        }
                    }
                }
            }
        }
        f->nativeSlotTypes = std::move(ty);
    }
}

void recomputeNativeTypes(LirProgram* prog) {
    // 不 reseed：保留 promoteGlobals 等 pass 搬运的 typed 槽种子，再传播一次。
    propagateNativeTypesImpl(prog, false);
}

static void propagateNativeTypes(LirProgram* prog) { propagateNativeTypesImpl(prog, false); }

std::shared_ptr<LirProgram> lowerProgram(const std::shared_ptr<VmCode>& code) {
    auto prog = std::make_shared<LirProgram>();
    // 内置名集合（解释器清单）：与 lir_lower._builtin_names() 同源。
    std::unordered_set<std::string> builtinSet;
    for (const auto& kv : builtinTypeHints()) builtinSet.insert(kv.first);
    lowerVmCode(code.get(), builtinSet, prog.get());
    // 【可鉴符】顶层可鉴符按 g[] 下标进入程序级元数据。
    if (!code->nativeVarTypes.empty()) {
        for (const auto& kv : code->nativeVarTypes) {
            if (kv.first.compare(0, 3, "@g:") != 0) continue;
            const int g = std::atoi(kv.first.c_str() + 3);
            if (g < 0) continue;
            if (prog->globalNativeTypes.size() <= (size_t)g) {
                prog->globalNativeTypes.resize((size_t)g + 1, NativeType::None);
            }
            prog->globalNativeTypes[(size_t)g] = kv.second;
        }
    }
    propagateNativeTypes(prog.get());
    unifyConstPool(prog.get());
    relabelBuiltinCalls(prog.get());
    const std::vector<std::string> errs = prog->verify();
    if (!errs.empty()) {
        std::string msg = "LIR 结构自检失败: ";
        for (size_t k = 0; k < errs.size() && k < 5; k++) {
            if (k) msg += "; ";
            msg += errs[k];
        }
        lowerFail(msg);
    }
    return prog;
}

}  // namespace qotc
