#include "qot/mir_module.h"

namespace qotc {

MirModule::MirModule(TyInterner* types) : types_(types) {
    // 协议方法号固定前缀（与 QotMirProtoMid / qotmir_rt.cpp 同序）。
    method_names = {
        "__add__", "__sub__", "__mul__", "__div__", "__mod__",
        "__eq__", "__index_get", "__index_set", "__for_keys", "__iter_len", "__to_str",
        "__lt__", "__le__", "__gt__", "__ge__", "__ne__",
    };
}

int32_t MirModule::intern_field(const std::string& name) {
    for (size_t i = 0; i < field_names.size(); ++i)
        if (field_names[i] == name) return static_cast<int32_t>(i);
    field_names.push_back(name);
    return static_cast<int32_t>(field_names.size() - 1);
}

int32_t MirModule::intern_method(const std::string& name) {
    for (size_t i = 0; i < method_names.size(); ++i)
        if (method_names[i] == name) return static_cast<int32_t>(i);
    method_names.push_back(name);
    return static_cast<int32_t>(method_names.size() - 1);
}

int32_t MirModule::field_id(const std::string& name) const {
    for (size_t i = 0; i < field_names.size(); ++i)
        if (field_names[i] == name) return static_cast<int32_t>(i);
    return -1;
}

int32_t MirModule::method_id(const std::string& name) const {
    for (size_t i = 0; i < method_names.size(); ++i)
        if (method_names[i] == name) return static_cast<int32_t>(i);
    return -1;
}

Body make_empty_body(FuncId func, const FnSig& sig) {
    Body body;
    body.func = func;
    body.arg_count = static_cast<uint32_t>(sig.params.size());
    LocalDecl ret;
    ret.ty = sig.ret ? sig.ret : nullptr;
    body.locals.push(ret);  // local 0：返回值槽
    for (size_t i = 0; i < sig.params.size(); ++i) {
        LocalDecl decl;
        decl.ty = sig.params[i];
        decl.is_arg = true;
        body.locals.push(decl);
    }
    body.blocks.push(BlockData{});
    body.preds.emplace_back();
    return body;
}

FuncId MirModule::add_user(const std::string& name, const FnSig& sig) {
    FuncDecl fd;
    fd.name = name;
    fd.sig = sig;
    const FuncId id(static_cast<uint32_t>(funcs_.size()));
    fd.body = make_empty_body(id, sig);
    funcs_.push_back(std::move(fd));
    by_name_[name] = id;  // 重复顶层函数：后定义覆盖先定义（旧管线口径）
    return id;
}

FuncId MirModule::add_extern(const std::string& name, const FnSig& sig) {
    FuncDecl fd;
    fd.name = name;
    fd.sig = sig;
    fd.is_extern = true;
    const FuncId id(static_cast<uint32_t>(funcs_.size()));
    funcs_.push_back(std::move(fd));
    if (!by_name_.count(name)) by_name_[name] = id;
    return id;
}

FuncId MirModule::add_builtin(int builtin_id, const std::string& name, const FnSig& sig) {
    FuncDecl fd;
    fd.name = name;
    fd.sig = sig;
    fd.is_builtin = true;
    fd.builtin_id = builtin_id;
    const FuncId id(static_cast<uint32_t>(funcs_.size()));
    funcs_.push_back(std::move(fd));
    if (!by_name_.count(name)) by_name_[name] = id;
    return id;
}

FuncId MirModule::find(const std::string& name) const {
    auto it = by_name_.find(name);
    if (it == by_name_.end()) return FuncId{};
    return it->second;
}

}  // namespace qotc
