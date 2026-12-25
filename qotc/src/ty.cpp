#include "qot/ty.h"

#include <sstream>

namespace qotc {

TyInterner::TyInterner() {
    auto mk = [&](KindSlot slot, TyKind kind) {
        TyData d;
        d.kind = kind;
        simple_[static_cast<size_t>(slot)] = add(std::move(d));
    };
    mk(KindSlot::Bottom, TyKind::Bottom);
    mk(KindSlot::Any, TyKind::Any);
    mk(KindSlot::Top, TyKind::Top);
    mk(KindSlot::I32, TyKind::I32);
    mk(KindSlot::U32, TyKind::U32);
    mk(KindSlot::I64, TyKind::I64);
    mk(KindSlot::U64, TyKind::U64);
    mk(KindSlot::F32, TyKind::F32);
    mk(KindSlot::F64, TyKind::F64);
    mk(KindSlot::Bool, TyKind::Bool);
    mk(KindSlot::Ptr, TyKind::Ptr);
    mk(KindSlot::Str, TyKind::Str);
    mk(KindSlot::Arr, TyKind::Arr);
    mk(KindSlot::Dict, TyKind::Dict);
    mk(KindSlot::Env, TyKind::Env);
    mk(KindSlot::Err, TyKind::Err);
    mk(KindSlot::None, TyKind::None);
}

Ty TyInterner::add(TyData data) {
    pool_.push_back(std::move(data));
    Ty p = &pool_.back();
    ptrs_.insert(p);
    return p;
}

Ty TyInterner::obj(ClassId class_id) {
    auto it = objs_.find(class_id);
    if (it != objs_.end()) return it->second;
    TyData d;
    d.kind = TyKind::Obj;
    d.class_id = class_id;
    Ty p = add(std::move(d));
    objs_.emplace(class_id, p);
    return p;
}

Ty TyInterner::closure(const FnSig& sig) {
    auto it = closures_.find(sig);
    if (it != closures_.end()) return it->second;
    TyData d;
    d.kind = TyKind::Closure;
    d.sig = sig;
    Ty p = add(std::move(d));
    closures_.emplace(p->sig, p);
    return p;
}

Ty TyInterner::func(const FnSig& sig) {
    auto it = funcs_.find(sig);
    if (it != funcs_.end()) return it->second;
    TyData d;
    d.kind = TyKind::Func;
    d.sig = sig;
    Ty p = add(std::move(d));
    funcs_.emplace(p->sig, p);
    return p;
}

namespace {

bool is_widening_pair(Ty from, Ty to) {
    // 只对可鉴符标量整数/浮点应用 nativeImplicitOk 的安全扩宽表。
    NativeType nf, nt;
    if (!ty_to_native(from, &nf) || !ty_to_native(to, &nt)) return false;
    if (nf == nt) return false;
    return nativeImplicitOk(nf, nt);
}

}  // namespace

Ty TyInterner::join(Ty a, Ty b) const {
    if (!a) return b;
    if (!b) return a;
    Ty bottom = simple_[static_cast<size_t>(KindSlot::Bottom)];
    Ty top = simple_[static_cast<size_t>(KindSlot::Top)];
    Ty any = simple_[static_cast<size_t>(KindSlot::Any)];
    if (a == bottom) return b;
    if (b == bottom) return a;
    if (a == top || b == top) return top;
    if (a == any || b == any) return any;
    if (a == b) return a;
    // 两个不同具体类型：仅安全扩宽对可以合并，其余冲突降级为 Top。
    if (is_widening_pair(a, b)) return b;
    if (is_widening_pair(b, a)) return a;
    return top;
}

bool TyInterner::join_into(Ty& dst, Ty src) const {
    Ty joined = join(dst, src);
    if (joined == dst) return false;
    dst = joined;
    return true;
}

bool ty_is_dynamic_rc(Ty t) {
    if (!t) return false;
    return t->kind == TyKind::Any || t->kind == TyKind::Top;
}

bool ty_is_typed_heap_object(Ty t) {
    if (!t) return false;
    switch (t->kind) {
        case TyKind::Str:
        case TyKind::Arr:
        case TyKind::Dict:
        case TyKind::Obj:
        case TyKind::Closure:
        case TyKind::Env:
        case TyKind::Err:
            return true;
        default:
            return false;
    }
}

bool ty_needs_ownership(Ty t) {
    return ty_is_dynamic_rc(t) || ty_is_typed_heap_object(t);
}

bool ty_allows_typed_only(Ty t) {
    if (!t) return false;
    return t->kind != TyKind::Any && t->kind != TyKind::Top && t->kind != TyKind::Bottom;
}

bool ty_is_scalar(Ty t) {
    if (!t) return true;
    switch (t->kind) {
        case TyKind::Bottom:
        case TyKind::I32:
        case TyKind::U32:
        case TyKind::I64:
        case TyKind::U64:
        case TyKind::F32:
        case TyKind::F64:
        case TyKind::Bool:
        case TyKind::Ptr:
        case TyKind::Func:
        case TyKind::None:
            return true;
        default:
            return false;
    }
}

bool ty_to_native(Ty t, NativeType* out) {
    if (!t) return false;
    NativeType nt = NativeType::None;
    switch (t->kind) {
        case TyKind::I32: nt = NativeType::I32; break;
        case TyKind::U32: nt = NativeType::U32; break;
        case TyKind::I64: nt = NativeType::I64; break;
        case TyKind::U64: nt = NativeType::U64; break;
        case TyKind::F32: nt = NativeType::F32; break;
        case TyKind::F64: nt = NativeType::F64; break;
        case TyKind::Bool: nt = NativeType::Bool; break;
        case TyKind::Ptr: nt = NativeType::Ptr; break;
        case TyKind::Str: nt = NativeType::Str; break;
        case TyKind::Arr: nt = NativeType::Arr; break;
        case TyKind::Dict: nt = NativeType::Dict; break;
        case TyKind::Any: nt = NativeType::Any; break;
        default: return false;
    }
    if (out) *out = nt;
    return true;
}

Ty ty_from_native(TyInterner& tys, NativeType nt) {
    switch (nt) {
        case NativeType::I32: return tys.i32();
        case NativeType::U32: return tys.u32();
        case NativeType::I64: return tys.i64();
        case NativeType::U64: return tys.u64();
        case NativeType::F32: return tys.f32();
        case NativeType::F64: return tys.f64();
        case NativeType::Bool: return tys.bool_();
        case NativeType::Ptr: return tys.ptr();
        case NativeType::Str: return tys.str();
        case NativeType::Arr: return tys.arr();
        case NativeType::Dict: return tys.dict();
        case NativeType::Any: return tys.any();
        case NativeType::None: return nullptr;
    }
    return nullptr;
}

const char* ty_kind_name(TyKind kind) {
    switch (kind) {
        case TyKind::Bottom: return "bot";
        case TyKind::Any: return "any";
        case TyKind::I32: return "i32";
        case TyKind::U32: return "u32";
        case TyKind::I64: return "i64";
        case TyKind::U64: return "u64";
        case TyKind::F32: return "f32";
        case TyKind::F64: return "f64";
        case TyKind::Bool: return "bool";
        case TyKind::Ptr: return "ptr";
        case TyKind::Str: return "str";
        case TyKind::Arr: return "arr";
        case TyKind::Dict: return "dict";
        case TyKind::Obj: return "obj";
        case TyKind::Closure: return "closure";
        case TyKind::Func: return "func";
        case TyKind::Env: return "env";
        case TyKind::Err: return "err";
        case TyKind::None: return "none";
        case TyKind::Top: return "top";
    }
    return "?";
}

std::string ty_to_string(Ty t) {
    if (!t) return "<null>";
    if (t->kind == TyKind::Obj) {
        return "obj#" + std::to_string(t->class_id);
    }
    if (t->kind == TyKind::Closure || t->kind == TyKind::Func) {
        std::ostringstream out;
        out << ty_kind_name(t->kind) << "(";
        for (size_t i = 0; i < t->sig.params.size(); ++i) {
            if (i) out << ", ";
            out << ty_to_string(t->sig.params[i]);
        }
        if (t->sig.variadic) out << (t->sig.params.empty() ? "..." : ", ...");
        out << ") -> " << ty_to_string(t->sig.ret);
        return out.str();
    }
    return ty_kind_name(t->kind);
}

}  // namespace qotc
