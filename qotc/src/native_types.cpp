#include "qotc/native_types.h"

namespace qotc {

bool isNativeTypeKeyword(const std::string& s) {
    return nativeTypeFromKeyword(s) != NativeType::None;
}

NativeType nativeTypeFromKeyword(const std::string& s) {
    if (s == "i32") return NativeType::I32;
    if (s == "u32") return NativeType::U32;
    if (s == "i64") return NativeType::I64;
    if (s == "u64") return NativeType::U64;
    if (s == "f32") return NativeType::F32;
    if (s == "f64") return NativeType::F64;
    if (s == "bool") return NativeType::Bool;
    if (s == "ptr") return NativeType::Ptr;
    if (s == "str") return NativeType::Str;
    if (s == "arr") return NativeType::Arr;
    if (s == "dict") return NativeType::Dict;
    if (s == "any") return NativeType::Any;
    return NativeType::None;
}

const char* nativeTypeKeyword(NativeType t) {
    switch (t) {
        case NativeType::I32: return "i32";
        case NativeType::U32: return "u32";
        case NativeType::I64: return "i64";
        case NativeType::U64: return "u64";
        case NativeType::F32: return "f32";
        case NativeType::F64: return "f64";
        case NativeType::Bool: return "bool";
        case NativeType::Ptr: return "ptr";
        case NativeType::Str: return "str";
        case NativeType::Arr: return "arr";
        case NativeType::Dict: return "dict";
        case NativeType::Any: return "any";
        default: return "";
    }
}

const char* nativeTypeCppName(NativeType t) {
    switch (t) {
        case NativeType::I32: return "int32_t";
        case NativeType::U32: return "uint32_t";
        case NativeType::I64: return "long long";
        case NativeType::U64: return "unsigned long long";
        case NativeType::F32: return "float";
        case NativeType::F64: return "double";
        case NativeType::Bool: return "bool";
        case NativeType::Ptr: return "void*";
        case NativeType::Str: return "QStr*";
        case NativeType::Arr: return "QArr*";
        case NativeType::Dict: return "QObj*";
        case NativeType::Any: return "V16";
        default: return "V16";
    }
}

bool isNativeInteger(NativeType t) {
    return t == NativeType::I32 || t == NativeType::U32 ||
           t == NativeType::I64 || t == NativeType::U64;
}

bool isNativeFloat(NativeType t) {
    return t == NativeType::F32 || t == NativeType::F64;
}

bool isNativeStatic(NativeType t) {
    return t != NativeType::None && t != NativeType::Any;
}

}  // namespace qotc
