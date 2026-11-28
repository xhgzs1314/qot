// 内建函数类型提示（builtins.toml 的 C++ 视图）。
//
// 与 Python 侧 builtin_func.BuiltFunc.type_hints 同源：
//   hint = (argc, args_types, ret)；argc == -1 表示不校验个数；
//   args_types 含 "any" 表示不校验类型；别名与规范名共用同一 hint。
#pragma once

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace qotc {

// GenBuiltin.flags 位（与 qotc/tools/gen_builtins.py 的 flags_of 一致）。
constexpr int kGenFlagNative = 1;
constexpr int kGenFlagNumeric = 2;
constexpr int kGenFlagAllocFree = 4;
constexpr int kGenFlagMutatesContainer = 8;
constexpr int kGenFlagCallsBack = 16;

struct BuiltinHint {
    int argc = -1;
    std::vector<std::string> args;
    std::string ret = "any";
};

// 生成表条目（builtins_gen.cpp）。
struct GenBuiltin {
    const char* name;
    int argc;
    const char* args;  // '|' 分隔
    const char* ret;
    bool alias;
    int flags;
    const char* native;   // qotrt 符号后缀（'' = 无 native 引擎）
    const char* engines;  // '|' 分隔的引擎名（interp/native/vm/...）
};

extern const GenBuiltin kGenBuiltins[];
extern const int kGenBuiltinCount;

// 惰性构建一次；QOT_NO_ALIAS=1 时跳过别名（与 Python 的 A/B 开关同语义）。
const std::unordered_map<std::string, BuiltinHint>& builtinTypeHints();

// 清单派生集合（与 qot_builtins 同名函数逐条对齐）：
//   aotBuiltinNames()      = aot_supported().keys()（含别名，QOT_NO_ALIAS 关别名）
//   numericBuiltinNames()  = numeric_builtins()（仅规范名）
//   allocFreeBuiltinNames()/containerMutatorNames()/callbackBuiltinNames() 同理
const std::unordered_set<std::string>& aotBuiltinNames();
const std::unordered_set<std::string>& numericBuiltinNames();
const std::unordered_set<std::string>& allocFreeBuiltinNames();
const std::unordered_set<std::string>& containerMutatorNames();
const std::unordered_set<std::string>& callbackBuiltinNames();

// ---- cgen 用的两件查询（与 Python 侧 qot_builtins 同源）----
// aotBuiltinSymbol：名字（含别名）→ native 符号后缀；不在 AOT 支持集/别名
//   被 QOT_NO_ALIAS 关闭 → nullptr。等价 Python `aot_supported().get(nm)`。
// engineOfBuiltin：名字（规范名或别名）→ 引擎名列表；未登记 → 空。
//   等价 Python `engine_of(nm)`（错误文案用）。
const char* aotBuiltinSymbol(const std::string& name);
std::vector<std::string> engineOfBuiltin(const std::string& name);

}  // namespace qotc
