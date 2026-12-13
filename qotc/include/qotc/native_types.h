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

}  // namespace qotc
