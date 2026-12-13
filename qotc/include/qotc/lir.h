// QOT LIR（qotc）—— 逐条复刻 lir.py：46 个 op（号段冻结）+ dump/serialize/verify。
//
// 槽位编号与字节码操作数完全兼容：bit31/bit30 = GLOBAL_BIT，bit29 = UPVAL_BIT；
// 低 29 位为槽号。f 槽独立编号（f0..fN）。
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "qotc/common.h"
#include "qotc/native_types.h"

namespace qotc {

// ---- 指令号（冻结；只能追加）----
enum LirOp : uint8_t {
    LIR_CONST_F64 = 0,
    LIR_CONST_VAL = 1,
    LIR_LOAD_F64 = 2,
    LIR_STORE_F64 = 3,
    LIR_MOV_V = 4,
    LIR_MOV_F = 5,
    LIR_ADD_F = 6,
    LIR_SUB_F = 7,
    LIR_MUL_F = 8,
    LIR_DIV_F = 9,
    LIR_MOD_F = 10,
    LIR_POW_F = 11,
    LIR_CMP_F = 12,
    LIR_NEG_F = 13,
    LIR_ARITH_GEN = 14,
    LIR_UNARY_GEN = 15,
    LIR_BR_IF_NOT = 16,
    LIR_BR_IF = 17,
    LIR_BR_F = 18,
    LIR_JMP = 19,
    LIR_RET_V = 20,
    LIR_RET_F = 21,
    LIR_CALL_USER = 22,
    LIR_CALL_BUILTIN = 23,
    LIR_CALL_MODULE = 24,
    LIR_CALL_DYNAMIC = 25,
    LIR_INDEX_GET = 26,
    LIR_INDEX_SET = 27,
    LIR_MAKE_ARRAY = 28,
    LIR_MAKE_DICT = 29,
    LIR_REQUIRE = 30,
    LIR_STOP = 31,
    LIR_NOP = 32,
    LIR_GUARD_NUM = 33,
    LIR_ARENA_PUSH = 34,
    LIR_ARENA_RESET = 35,
    LIR_THROW = 36,
    LIR_TRY_PUSH = 37,
    LIR_TRY_POP = 38,
    LIR_ENV_NEW = 39,
    LIR_MAKE_CLOSURE = 40,
    LIR_THROWVAL = 41,
    LIR_FIELD_GET = 42,
    LIR_FIELD_SET = 43,
    LIR_CALL_OMETHOD = 44,
    LIR_GUARD_TYPE = 45,
    LIR_OP_COUNT = 46
};

constexpr uint32_t LIR_GLOBAL_BIT = 0x40000000u;
constexpr uint32_t LIR_UPVAL_BIT = 0x20000000u;

// 语义子码（与 bytecode.Compiler._binop_map 一致）
constexpr int LOP_ADD = 1, LOP_SUB = 2, LOP_MUL = 3, LOP_DIV = 4, LOP_MOD = 5, LOP_POW = 6;
constexpr int LOP_GT = 7, LOP_LT = 8, LOP_GE = 9, LOP_LE = 10, LOP_EQ = 11, LOP_NE = 12;
constexpr int LOP_AND = 13, LOP_OR = 14;
constexpr int LOP_UMINUS = 1, LOP_NOT = 2;

const char* lirOpName(uint8_t op);

struct LirInstr {
    uint8_t op = LIR_NOP;
    int32_t dst = -1;
    int32_t a = -1;
    int32_t b = -1;
    int32_t c = -1;
    double imm = 0.0;
    int32_t pred = 0;
    int32_t target = 0;
    int32_t func_idx = 0;
    int32_t argc = 0;
    std::vector<int32_t> args;
    int32_t name_idx = 0;
    int32_t str_idx = 0;
    // _src_op：F64 改写组「回指原通用指令」。用 shared_ptr 复刻 Python 的对象
    // 共享语义（克隆共享同一对象、`id()` 可作去重键、字段可就地改写）。
    std::shared_ptr<LirInstr> srcOp;
    bool no_inline = false; // _no_inline
    int8_t spec_type = -1;  // _spec_type（PROMAX-G4）

    LirInstr() = default;
    explicit LirInstr(uint8_t o) : op(o) {}
};

// LIR 常量池的值（lowering 的 _unify_const_pool 用）。
struct LirConstVal {
    enum class Kind : uint8_t { None, Bool, Int, Float, Str, Bytes, Code };
    Kind kind = Kind::None;
    bool b = false;
    bool big = false;  // Int：任意精度（bigText 十进制）
    int64_t i = 0;
    std::string bigText;
    double f = 0.0;
    std::string s;             // Str/Bytes
    const void* code = nullptr; // Code：VMCode 身份（去重键）
};

struct LirFunction {
    std::string name;
    std::string kind = "main";  // 'main' | 'user'
    int n_slots_v = 0;
    int n_slots_f = 0;
    int n_bind_slots = 0;
    std::vector<LirInstr> instrs;
    std::vector<std::string> req_names;
    std::unordered_map<int, char> slot_forms;      // 槽号 -> 'v' | 'f'
    std::vector<std::pair<int, int>> entry_guards;  // [(v槽, f槽)]
    std::vector<std::string> name_table;            // funcNames（CALL idx 解析）
    std::vector<std::string> cap_names;             // F1 捕获名
    std::unordered_map<std::string, int> cap_env_idx;
    bool clo_form = false;
    std::vector<LirConstVal> block_pool;  // 块相对常量池（lowering 期）
    std::set<int32_t> f64_slots;         // infer_f64 导出的已证明 F64 槽集合
    // 【可鉴符】按槽号记录的原生类型；不进 dump/serialize，不影响对拍。
    std::vector<NativeType> nativeSlotTypes;
    NativeType nativeReturn = NativeType::None;
    std::vector<NativeType> nativeParamTypes;

    int allocV() { return n_slots_v++; }
    int allocF() { return n_slots_f++; }
    int emit(const LirInstr& i) {
        instrs.push_back(i);
        return (int)instrs.size() - 1;
    }
    std::vector<std::string> verify() const;

    
    std::vector<int> runtimeDepths() const;
};

struct LirObjClass {
    std::string name;
    std::vector<std::string> fields;
    std::vector<std::pair<std::string, std::string>> methods;
};

struct LirObjMeta {
    std::vector<LirObjClass> classes;
    std::unordered_map<std::string, int> fieldIds;
    std::unordered_map<std::string, int> methodIds;
    std::vector<std::string> fieldOrder;
    std::vector<std::string> methodOrder;
    int nfields = 0;
    int nmethods = 0;
};

struct LirProgram {
    LirFunction main;             // kind='main'
    std::map<int, LirFunction> funcs;  // const_idx -> 函数（按 key 升序）
    bool aggressive = false;
    std::vector<LirConstVal> const_pool;
    bool hasObjMeta = false;
    LirObjMeta objmeta;
    // N-04：用户函数的 v1 深拷贝快照（cgen 双体快速入口用；不参与 dump）。
    std::map<std::string, LirFunction> fast_snapshots;

    // 【可鉴符】全局 typed 槽（按 g[] 下标），不进 dump/serialize。
    std::vector<NativeType> globalNativeTypes;

    std::vector<const LirFunction*> allFuncs() const;
    std::vector<LirFunction*> allFuncsMut();
    const LirFunction* findFunc(const std::string& name) const;
    std::vector<std::string> verify() const;

    // Python `'\n'.join(lines)`（无结尾换行）。
    std::string dump() const;

    // QLIR v1 二进制（lir.py:351-420 逐位）。
    std::string serialize() const;
    static bool deserialize(const std::string& data, LirProgram* out, std::string* err);
};

// LirInstr 的 `_fmt_instr` 文本（dump 用）。
std::string lirInstrText(const LirInstr& i);

}  // namespace qotc
