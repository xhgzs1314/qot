#include "qotc/lir.h"

#include <algorithm>
#include <cstring>

namespace qotc {

namespace {

const char* kNames[LIR_OP_COUNT] = {
    "CONST_F64", "CONST_VAL", "LOAD_F64", "STORE_F64", "MOV_V", "MOV_F",
    "ADD_F", "SUB_F", "MUL_F", "DIV_F", "MOD_F", "POW_F", "CMP_F", "NEG_F",
    "ARITH_GEN", "UNARY_GEN", "BR_IF_NOT", "BR_IF", "BR_F", "JMP", "RET_V",
    "RET_F", "CALL_USER", "CALL_BUILTIN", "CALL_MODULE", "CALL_DYNAMIC",
    "INDEX_GET", "INDEX_SET", "MAKE_ARRAY", "MAKE_DICT", "REQUIRE", "STOP",
    "NOP", "GUARD_NUM", "ARENA_PUSH", "ARENA_RESET", "THROW", "TRY_PUSH",
    "TRY_POP", "ENV_NEW", "MAKE_CLOSURE", "THROWVAL", "FIELD_GET",
    "FIELD_SET", "CALL_OMETHOD", "GUARD_TYPE"};

const char* domOf(uint8_t op) {
    return (op == LIR_LOAD_F64 || op == LIR_MOV_F) ? "f" : "v";
}

const char* srcDomOf(uint8_t op) {
    return (op == LIR_MOV_F || op == LIR_STORE_F64) ? "f" : "v";
}

std::string listRepr(const std::vector<int32_t>& v) {
    std::string out = "[";
    for (size_t k = 0; k < v.size(); k++) {
        if (k) out += ", ";
        out += std::to_string(v[k]);
    }
    out += "]";
    return out;
}

std::string strListRepr(const std::vector<std::string>& v) {
    std::string out = "[";
    for (size_t k = 0; k < v.size(); k++) {
        if (k) out += ", ";
        out += "'";
        out += v[k];
        out += "'";
    }
    out += "]";
    return out;
}

}  // namespace

const char* lirOpName(uint8_t op) {
    if (op >= LIR_OP_COUNT) return "?";
    return kNames[op];
}

std::string lirInstrText(const LirInstr& i) {
    const char* n = lirOpName(i.op);
    char buf[512];
    switch (i.op) {
        case LIR_CONST_F64:
            return std::string(n) + " f" + std::to_string(i.dst) + ", " + pyReprDouble(i.imm);
        case LIR_CONST_VAL:
            return std::string(n) + " v" + std::to_string(i.dst) + ", const[" +
                   std::to_string(i.a) + "]";
        case LIR_LOAD_F64:
        case LIR_STORE_F64:
        case LIR_MOV_V:
        case LIR_MOV_F:
            return std::string(n) + " " + domOf(i.op) + std::to_string(i.dst) + ", " +
                   srcDomOf(i.op) + std::to_string(i.a);
        case LIR_ADD_F:
        case LIR_SUB_F:
        case LIR_MUL_F:
        case LIR_DIV_F:
        case LIR_MOD_F:
        case LIR_POW_F:
            return std::string(n) + " f" + std::to_string(i.dst) + ", f" + std::to_string(i.a) +
                   ", f" + std::to_string(i.b);
        case LIR_CMP_F:
            return std::string(n) + " v" + std::to_string(i.dst) + ", f" + std::to_string(i.a) +
                   ", f" + std::to_string(i.b) + ", pred=" + std::to_string(i.pred);
        case LIR_NEG_F:
            return std::string(n) + " f" + std::to_string(i.dst) + ", f" + std::to_string(i.a);
        case LIR_ARITH_GEN:
            return std::string(n) + " v" + std::to_string(i.dst) + ", v" + std::to_string(i.a) +
                   ", v" + std::to_string(i.b) + ", op=" + std::to_string(i.pred);
        case LIR_UNARY_GEN:
            return std::string(n) + " v" + std::to_string(i.dst) + ", v" + std::to_string(i.a) +
                   ", op=" + std::to_string(i.pred);
        case LIR_BR_IF_NOT:
        case LIR_BR_IF:
            return std::string(n) + " v" + std::to_string(i.a) + " -> L" +
                   std::to_string(i.target);
        case LIR_BR_F:
            return std::string(n) + " f" + std::to_string(i.a) + " -> L" +
                   std::to_string(i.target);
        case LIR_JMP:
            return std::string("JMP -> L") + std::to_string(i.target);
        case LIR_RET_V:
            return std::string("RET_V v") + std::to_string(i.a);
        case LIR_RET_F:
            return std::string("RET_F f") + std::to_string(i.a);
        case LIR_CALL_USER:
        case LIR_CALL_BUILTIN:
        case LIR_CALL_MODULE:
            return std::string(n) + " v" + std::to_string(i.dst) + ", idx=" +
                   std::to_string(i.op == LIR_CALL_USER ? i.func_idx : i.name_idx) +
                   ", argc=" + std::to_string(i.argc) + ", args=" + listRepr(i.args);
        case LIR_CALL_DYNAMIC:
            return std::string("CALL_DYNAMIC v") + std::to_string(i.dst) + ", callee=v" +
                   std::to_string(i.a) + ", argc=" + std::to_string(i.argc) +
                   ", args=" + listRepr(i.args);
        case LIR_INDEX_GET:
            return std::string("INDEX_GET v") + std::to_string(i.dst) + ", v" +
                   std::to_string(i.a) + ", v" + std::to_string(i.b);
        case LIR_INDEX_SET:
            return std::string("INDEX_SET v") + std::to_string(i.a) + ", v" +
                   std::to_string(i.b) + ", v" + std::to_string(i.c);
        case LIR_MAKE_ARRAY:
            return std::string("MAKE_ARRAY v") + std::to_string(i.dst) + ", argc=" +
                   std::to_string(i.argc) + ", args=" + listRepr(i.args);
        case LIR_MAKE_DICT:
            return std::string("MAKE_DICT v") + std::to_string(i.dst) + ", count=" +
                   std::to_string(i.argc) + ", kv=" + listRepr(i.args);
        case LIR_REQUIRE:
            return std::string("REQUIRE v") + std::to_string(i.dst) + ", req[" +
                   std::to_string(i.str_idx) + "]";
        case LIR_THROW:
            return std::string("THROW v") + std::to_string(i.a);
        case LIR_TRY_PUSH:
            return std::string("TRY_PUSH -> L") + std::to_string(i.target);
        case LIR_THROWVAL:
            return std::string("THROWVAL v") + std::to_string(i.dst);
        case LIR_ENV_NEW:
            return std::string("ENV_NEW v") + std::to_string(i.dst) + ", caps=" +
                   std::to_string(i.a);
        case LIR_MAKE_CLOSURE:
            return std::string("MAKE_CLOSURE v") + std::to_string(i.dst) + ", fn=idx" +
                   std::to_string(i.func_idx) + ", env=" +
                   (i.a >= 0 ? ("v" + std::to_string(i.a)) : std::string("null"));
        case LIR_FIELD_GET:
            return std::string("FIELD_GET v") + std::to_string(i.dst) + ", v" +
                   std::to_string(i.a) + ", fid=" + std::to_string(i.pred);
        case LIR_FIELD_SET:
            return std::string("FIELD_SET v") + std::to_string(i.a) + ", v" +
                   std::to_string(i.c) + ", fid=" + std::to_string(i.pred);
        case LIR_CALL_OMETHOD:
            return std::string("CALL_OMETHOD v") + std::to_string(i.dst) + ", mid=" +
                   std::to_string(i.pred) + ", argc=" + std::to_string(i.argc) +
                   ", args=" + listRepr(i.args);
        case LIR_GUARD_NUM: {
            std::vector<std::string> items;
            for (int32_t s : i.args) {
                const uint32_t u = (uint32_t)s;
                if (u & LIR_GLOBAL_BIT) {
                    items.push_back("g" + std::to_string(u & ~LIR_GLOBAL_BIT));
                } else {
                    items.push_back("v" + std::to_string(u));
                }
            }
            return std::string("GUARD_NUM ") + strListRepr(items) + " -> L" +
                   std::to_string(i.target);
        }
        case LIR_STOP:
            return "STOP";
        default:
            (void)buf;
            return n;
    }
}

std::vector<std::string> LirFunction::verify() const {
    std::vector<std::string> errs;
    const int n = (int)instrs.size();
    for (int pc = 0; pc < n; pc++) {
        const LirInstr& i = instrs[(size_t)pc];
        if (i.op == LIR_BR_IF_NOT || i.op == LIR_BR_IF || i.op == LIR_BR_F ||
            i.op == LIR_JMP || i.op == LIR_GUARD_NUM || i.op == LIR_TRY_PUSH) {
            if (!(i.target >= 0 && i.target < n)) {
                errs.push_back("pc" + std::to_string(pc) + ": " +
                               lirOpName(i.op) + " 目标越界 L" + std::to_string(i.target));
            }
        }
        if (i.op == LIR_GUARD_NUM && i.args.empty()) {
            errs.push_back("pc" + std::to_string(pc) + ": GUARD_NUM 槽列表为空");
        }
        if (i.op == LIR_CALL_USER || i.op == LIR_CALL_BUILTIN || i.op == LIR_CALL_MODULE ||
            i.op == LIR_CALL_DYNAMIC || i.op == LIR_MAKE_ARRAY || i.op == LIR_CALL_OMETHOD) {
            if ((int)i.args.size() != i.argc) {
                errs.push_back("pc" + std::to_string(pc) + ": " + lirOpName(i.op) +
                               " argc=" + std::to_string(i.argc) + " 但 args=" +
                               std::to_string(i.args.size()) + " 个");
            }
        }
        if (i.op == LIR_MAKE_DICT && (int)i.args.size() != 2 * i.argc) {
            errs.push_back("pc" + std::to_string(pc) + ": MAKE_DICT count=" +
                           std::to_string(i.argc) + " 但 kv=" +
                           std::to_string(i.args.size()) + " 个");
        }
    }
    return errs;
}

// 【F-EXDEPTH】运行期着陆点深度（见 lir.h 注释）。
std::vector<int> LirFunction::runtimeDepths() const {
    const int n = (int)instrs.size();
    std::vector<int> d((size_t)n + 1, -1);
    if (n <= 0) return d;
    std::vector<int> work;
    d[0] = 0;
    work.push_back(0);
    auto relax = [&](int pc, int v) {
        if (pc < 0 || pc > n) return;
        const int cur = d[(size_t)pc];
        if (cur < 0) {
            d[(size_t)pc] = v;
            work.push_back(pc);
        } else if (v < cur) {
            d[(size_t)pc] = v;
            work.push_back(pc);
        }
    };
    while (!work.empty()) {
        const int pc = work.back();
        work.pop_back();
        const int out = d[(size_t)pc];
        if (pc >= n) continue;
        const LirInstr& i = instrs[(size_t)pc];
        switch (i.op) {
            case LIR_TRY_PUSH:
                relax(pc + 1, out + 1);
                relax(i.target, out);  // 异常边：landing 处本帧已被摘除
                break;
            case LIR_TRY_POP:
                relax(pc + 1, out > 0 ? out - 1 : 0);
                break;
            case LIR_JMP:
                relax(i.target, out);
                break;
            case LIR_BR_IF_NOT:
            case LIR_BR_IF:
            case LIR_BR_F:
            case LIR_GUARD_NUM:
            case LIR_GUARD_TYPE:
                relax(i.target, out);
                relax(pc + 1, out);
                break;
            case LIR_RET_V:
            case LIR_RET_F:
            case LIR_STOP:
            case LIR_THROW:
                break;  // 无顺序后继（THROW 由 TRY_PUSH 的异常边建模）
            default:
                relax(pc + 1, out);
                break;
        }
    }
    // 不可达指令回填线性深度（与旧模型逐字一致，死代码零差异）。
    int lin = 0;
    for (int pc = 0; pc <= n; pc++) {
        if (d[(size_t)pc] < 0) d[(size_t)pc] = lin;
        if (pc < n) {
            if (instrs[(size_t)pc].op == LIR_TRY_PUSH) lin++;
            else if (instrs[(size_t)pc].op == LIR_TRY_POP && lin > 0) lin--;
        }
    }
    return d;
}

std::vector<const LirFunction*> LirProgram::allFuncs() const {
    std::vector<const LirFunction*> out;
    out.push_back(&main);
    for (const auto& kv : funcs) out.push_back(&kv.second);  // std::map 已按 key 升序
    return out;
}

std::vector<LirFunction*> LirProgram::allFuncsMut() {
    std::vector<LirFunction*> out;
    out.push_back(&main);
    for (auto& kv : funcs) out.push_back(&kv.second);
    return out;
}

const LirFunction* LirProgram::findFunc(const std::string& name) const {
    if (main.name == name) return &main;
    for (const auto& kv : funcs) {
        if (kv.second.name == name) return &kv.second;
    }
    return nullptr;
}

std::vector<std::string> LirProgram::verify() const {
    std::vector<std::string> errs;
    for (const LirFunction* f : allFuncs()) {
        for (const std::string& e : f->verify()) {
            errs.push_back((f->name.empty() ? std::string("<main>") : f->name) + ": " + e);
        }
    }
    return errs;
}

std::string LirProgram::dump() const {
    std::string out;
    for (const LirFunction* f : allFuncs()) {
        if (!out.empty()) out.push_back('\n');
        char head[256];
        std::snprintf(head, sizeof(head), "=== %s (%s)  slotsV=%d slotsF=%d ===",
                      f->name.empty() ? "<main>" : f->name.c_str(), f->kind.c_str(),
                      f->n_slots_v, f->n_slots_f);
        out += head;
        for (size_t pc = 0; pc < f->instrs.size(); pc++) {
            char line[64];
            std::snprintf(line, sizeof(line), "\n%4d: ", (int)pc);
            out += line;
            out += "LirInstr(";
            out += lirInstrText(f->instrs[pc]);
            out += ")";
        }
    }
    return out;
}

// ---------------------------------------------------------------- 序列化
namespace {

void putU8(std::string& b, uint8_t v) { b.push_back((char)v); }

void putU16(std::string& b, uint16_t v) {
    b.push_back((char)(v & 0xFF));
    b.push_back((char)((v >> 8) & 0xFF));
}

void putU32(std::string& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back((char)((v >> (8 * i)) & 0xFF));
}

void putF64(std::string& b, double d) {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, 8);
    for (int i = 0; i < 8; i++) b.push_back((char)((bits >> (8 * i)) & 0xFF));
}

void putStrList(std::string& b, const std::vector<std::string>& list) {
    putU32(b, (uint32_t)list.size());
    for (const std::string& s : list) {
        putU32(b, (uint32_t)s.size());
        b += s;
    }
}

std::string packInstr(const LirInstr& i) {
    std::string b;
    putU8(b, i.op);
    switch (i.op) {
        case LIR_CONST_F64:
            putU16(b, (uint16_t)i.dst);
            putF64(b, i.imm);
            break;
        case LIR_CONST_VAL:
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)i.a);
            break;
        case LIR_LOAD_F64:
            putU16(b, (uint16_t)i.dst);
            putU32(b, (uint32_t)i.a);
            break;
        case LIR_STORE_F64:
            putU32(b, (uint32_t)i.dst);
            putU16(b, (uint16_t)i.a);
            break;
        case LIR_MOV_V:
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)i.a);
            break;
        case LIR_MOV_F:
            putU16(b, (uint16_t)i.dst);
            putU16(b, (uint16_t)i.a);
            break;
        case LIR_ADD_F:
        case LIR_SUB_F:
        case LIR_MUL_F:
        case LIR_DIV_F:
        case LIR_MOD_F:
        case LIR_POW_F:
            putU16(b, (uint16_t)i.dst);
            putU16(b, (uint16_t)i.a);
            putU16(b, (uint16_t)i.b);
            break;
        case LIR_CMP_F:
            putU32(b, (uint32_t)i.dst);
            putU16(b, (uint16_t)i.a);
            putU16(b, (uint16_t)i.b);
            putU8(b, (uint8_t)i.pred);
            break;
        case LIR_NEG_F:
            putU16(b, (uint16_t)i.dst);
            putU16(b, (uint16_t)i.a);
            break;
        case LIR_ARITH_GEN:
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)i.a);
            putU32(b, (uint32_t)i.b);
            putU8(b, (uint8_t)i.pred);
            break;
        case LIR_UNARY_GEN:
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)i.a);
            putU8(b, (uint8_t)i.pred);
            break;
        case LIR_BR_IF_NOT:
        case LIR_BR_IF:
            putU32(b, (uint32_t)i.a);
            putU32(b, (uint32_t)i.target);
            break;
        case LIR_BR_F:
            putU16(b, (uint16_t)i.a);
            putU32(b, (uint32_t)i.target);
            break;
        case LIR_JMP:
            putU32(b, (uint32_t)i.target);
            break;
        case LIR_RET_V:
            putU32(b, (uint32_t)i.a);
            break;
        case LIR_RET_F:
            putU16(b, (uint16_t)i.a);
            break;
        case LIR_CALL_USER:
        case LIR_CALL_BUILTIN:
        case LIR_CALL_MODULE: {
            const int32_t idx = i.op == LIR_CALL_USER ? i.func_idx : i.name_idx;
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)idx);
            putU16(b, (uint16_t)i.argc);
            for (int32_t a : i.args) putU32(b, (uint32_t)a);
            break;
        }
        case LIR_CALL_DYNAMIC:
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)i.a);
            putU16(b, (uint16_t)i.argc);
            for (int32_t a : i.args) putU32(b, (uint32_t)a);
            break;
        case LIR_INDEX_GET:
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)i.a);
            putU32(b, (uint32_t)i.b);
            break;
        case LIR_INDEX_SET:
            putU32(b, (uint32_t)i.a);
            putU32(b, (uint32_t)i.b);
            putU32(b, (uint32_t)i.c);
            break;
        case LIR_MAKE_ARRAY:
            putU32(b, (uint32_t)i.dst);
            putU16(b, (uint16_t)i.argc);
            for (int32_t a : i.args) putU32(b, (uint32_t)a);
            break;
        case LIR_MAKE_DICT:
            putU32(b, (uint32_t)i.dst);
            putU16(b, (uint16_t)i.argc);
            for (int32_t a : i.args) putU32(b, (uint32_t)a);
            break;
        case LIR_REQUIRE:
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)i.str_idx);
            break;
        case LIR_GUARD_NUM:
            putU32(b, (uint32_t)i.target);
            putU16(b, (uint16_t)i.args.size());
            for (int32_t s : i.args) putU32(b, (uint32_t)s);
            break;
        case LIR_THROW:
            putU32(b, (uint32_t)i.a);
            break;
        case LIR_TRY_PUSH:
            putU32(b, (uint32_t)i.target);
            break;
        case LIR_THROWVAL:
            putU32(b, (uint32_t)i.dst);
            break;
        case LIR_ENV_NEW:
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)i.a);
            break;
        case LIR_MAKE_CLOSURE:
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)i.func_idx);
            putU32(b, (uint32_t)i.a);
            break;
        case LIR_FIELD_GET:
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)i.a);
            putU32(b, (uint32_t)i.pred);
            break;
        case LIR_FIELD_SET:
            putU32(b, (uint32_t)i.a);
            putU32(b, (uint32_t)i.c);
            putU32(b, (uint32_t)i.pred);
            break;
        case LIR_CALL_OMETHOD:
            putU32(b, (uint32_t)i.dst);
            putU32(b, (uint32_t)i.name_idx);
            putU32(b, (uint32_t)i.pred);
            putU16(b, (uint16_t)i.argc);
            for (int32_t a : i.args) putU32(b, (uint32_t)a);
            break;
        case LIR_STOP:
        case LIR_NOP:
        case LIR_ARENA_PUSH:
        case LIR_ARENA_RESET:
        case LIR_TRY_POP:
            break;
        default:
            break;
    }
    return b;
}

}  // namespace

std::string LirProgram::serialize() const {
    std::string out = "QLIR";
    putU16(out, 1);
    const std::vector<const LirFunction*> fs = allFuncs();
    putU32(out, (uint32_t)fs.size());
    for (const LirFunction* f : fs) {
        putU8(out, f->kind == "main" ? 0 : 1);
        putU16(out, (uint16_t)f->name.size());
        out += f->name;
        putU16(out, (uint16_t)f->n_slots_v);
        putU16(out, (uint16_t)f->n_slots_f);
        putU16(out, (uint16_t)f->n_bind_slots);
        std::string rn;
        putStrList(rn, f->req_names);
        putU32(out, (uint32_t)rn.size());
        out += rn;
        putU32(out, (uint32_t)f->instrs.size());
        for (const LirInstr& i : f->instrs) out += packInstr(i);
    }
    return out;
}

bool LirProgram::deserialize(const std::string& data, LirProgram* out, std::string* err) {
    (void)data;
    (void)out;
    if (err) *err = "LIR deserialize 未实现（P3 只做发射侧对拍）";
    return false;
}

}  // namespace qotc
