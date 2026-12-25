#include "qot/mir_module.h"

namespace qotc {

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
    if (!by_name_.count(name)) by_name_[name] = id;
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
