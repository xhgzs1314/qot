// QOT-Ty：统一类型格（Rust 强类型 + QOT 动态/可鉴符双域）。
// 可鉴符类型表 native_types.cpp 并入此唯一类型系统（ty_from_native/ty_to_native）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "qot/idx.h"
#include "qotc/native_types.h"

namespace qotc {

enum class TyKind : uint8_t {
    Bottom,  // 不可达 / 未初始化
    Any,     // 动态域 V16（运行时带 tag）
    I32, U32, I64, U64, F32, F64, Bool, Ptr,  // 可鉴符标量（无 tag、无 RC）
    Str, Arr, Dict, Obj,                    // 堆对象句柄
    Closure, Func, Env, Err, None,          // 闭包/函数/环境/错误/空
    Top,                                    // 多类型冲突 → 动态逃生（join 结果，非覆盖）
};

struct TyData;

// Interned<Ty>：相同内容的 Ty 是同一个指针（指针等价即类型等价）。
using Ty = const TyData*;

struct FnSig {
    Ty ret = nullptr;
    std::vector<Ty> params;
    bool variadic = false;

    bool operator==(const FnSig& o) const {
        if (ret != o.ret || variadic != o.variadic || params.size() != o.params.size())
            return false;
        for (size_t i = 0; i < params.size(); ++i)
            if (params[i] != o.params[i]) return false;
        return true;
    }
};

struct FnSigHash {
    size_t operator()(const FnSig& s) const {
        size_t h = std::hash<const void*>()(s.ret);
        h ^= static_cast<size_t>(s.variadic) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        for (Ty p : s.params) {
            h ^= std::hash<const void*>()(p) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        }
        return h;
    }
};

struct TyData {
    TyKind kind = TyKind::Bottom;
    ClassId class_id = 0;  // 仅 Obj 有效
    FnSig sig;             // 仅 Closure/Func 有效
};

class TyInterner {
public:
    TyInterner();
    TyInterner(const TyInterner&) = delete;
    TyInterner& operator=(const TyInterner&) = delete;

    Ty bottom() const { return simple(KindSlot::Bottom); }
    Ty any() const { return simple(KindSlot::Any); }
    Ty top() const { return simple(KindSlot::Top); }
    Ty i32() const { return simple(KindSlot::I32); }
    Ty u32() const { return simple(KindSlot::U32); }
    Ty i64() const { return simple(KindSlot::I64); }
    Ty u64() const { return simple(KindSlot::U64); }
    Ty f32() const { return simple(KindSlot::F32); }
    Ty f64() const { return simple(KindSlot::F64); }
    Ty bool_() const { return simple(KindSlot::Bool); }
    Ty ptr() const { return simple(KindSlot::Ptr); }
    Ty str() const { return simple(KindSlot::Str); }
    Ty arr() const { return simple(KindSlot::Arr); }
    Ty dict() const { return simple(KindSlot::Dict); }
    Ty env() const { return simple(KindSlot::Env); }
    Ty err() const { return simple(KindSlot::Err); }
    Ty none() const { return simple(KindSlot::None); }

    Ty obj(ClassId class_id);
    Ty closure(const FnSig& sig);
    Ty func(const FnSig& sig);

    // 格上最小上界（按设计 §3.1 的规则）：
    //   Bottom∨T=T；T∨Top=Top；T∨Any=Any；T∨T=T；
    //   安全扩宽表（沿用 nativeImplicitOk）：I32∨I64=I64、U32∨U64=U64、
    //   U32∨I64=I64、F32∨F64=F64；其余不同具体类型 → Top（冲突降级，不覆盖）。
    Ty join(Ty a, Ty b) const;
    // JoinSemiLattice::join 语义：返回是否发生变化。
    bool join_into(Ty& dst, Ty src) const;

    bool owns(Ty t) const { return t != nullptr && ptrs_.count(t) != 0; }
    size_t size() const { return pool_.size(); }

private:
    enum class KindSlot : uint8_t {
        Bottom, Any, Top, I32, U32, I64, U64, F32, F64, Bool, Ptr,
        Str, Arr, Dict, Env, Err, None, Count,
    };
    Ty simple(KindSlot s) const { return simple_[static_cast<size_t>(s)]; }
    Ty add(TyData data);

    std::deque<TyData> pool_;
    std::unordered_set<const TyData*> ptrs_;
    Ty simple_[static_cast<size_t>(KindSlot::Count)]{};
    std::unordered_map<ClassId, Ty> objs_;
    std::unordered_map<FnSig, Ty, FnSigHash> closures_;
    std::unordered_map<FnSig, Ty, FnSigHash> funcs_;
};

// ---- 类型谓词（ownership_elaborate / verify 共用同一口径）----
bool ty_is_dynamic_rc(Ty t);       // Any / Top → 动态域：Retain/Release/Trace
bool ty_is_typed_heap_object(Ty t);  // typed Str/Arr/Dict/Obj/Closure/Env/Err → Drop
bool ty_needs_ownership(Ty t);     // dynamic_rc || typed_heap_object
bool ty_allows_typed_only(Ty t);   // 非 Any/Top/Bottom 的具体类型
bool ty_is_scalar(Ty t);

// ---- 可鉴符 NativeType ↔ QOT-Ty 唯一映射 ----
bool ty_to_native(Ty t, NativeType* out);
Ty ty_from_native(TyInterner& tys, NativeType nt);

const char* ty_kind_name(TyKind kind);
std::string ty_to_string(Ty t);

}  // namespace qotc
