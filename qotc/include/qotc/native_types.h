// 可鉴符（audited native symbol）的封闭类型集合。
// 权威定义见 docs/QOT-AOT后端形态与编译速度根因理论.md §8。
// 注意：这是「静态原生域」的专用类型系统，不与 Sema 的粗粒度
// number/string/... 混用；any 是动态逃生口，不属于静态原生域。
#pragma once

#include <cstdint>
#include <string>

namespace qotc {

enum class NativeType : uint8_t {
    None = 0,  // 非可鉴符
    I32,
    U32,
    I64,
    U64,
    F32,
    F64,
    Bool,
    Ptr,
    Str,
    Arr,
    Dict,
    Any,  // 动态逃生口（可鉴符声明为 any 仅表示显式动态边界）
};

bool isNativeTypeKeyword(const std::string& s);
NativeType nativeTypeFromKeyword(const std::string& s);
const char* nativeTypeKeyword(NativeType t);
const char* nativeTypeCppName(NativeType t);
bool isNativeInteger(NativeType t);
bool isNativeFloat(NativeType t);
bool isNativeStatic(NativeType t);  // Any 之外

// ---------------------------------------------------------------- 宽度等级表
// README「转换边界」承诺的判据：安全扩宽可隐式，窄化/符号变化必须显式。
//   i32 → i64 ✅    u32 → u64 ✅    u32 → i64 ✅    f32 → f64 ✅    同型 ✅
//   i32 → u32 ❌    i64 → u64 ❌    i64 → i32 ❌    u64 → u32 ❌
//   f64 → f32 ❌    任意 f* → i* ❌    任意 i* → f* ❌
// 同一张表同时服务：typed 变量初值 / typed 实参 / typed return / typed 赋值。
bool nativeImplicitOk(NativeType from, NativeType to);

// 原生整数类型可表示闭区间（long double 足以精确覆盖 u64/i64）。
// 非整数类型返回 false。
bool nativeIntRange(NativeType t, long double* lo, long double* hi);

// 浮点类型可精确表示的整数上界（f32 → 2^24，f64 → 2^53）；非浮点返回 0。
long double nativeFloatExactIntBound(NativeType t);

// 显式转换内建名（错误文案用）：i32 → "to_i32"；非标量映射返回 ""。
const char* nativeToFnName(NativeType t);

}  // namespace qotc
