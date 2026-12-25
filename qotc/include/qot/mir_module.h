// MirModule：函数级 MIR 容器（FuncId → 声明 + Body；内建/外部函数声明）。
#pragma once

#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#include "qot/mir.h"
#include "qot/ty.h"

namespace qotc {

struct FuncDecl {
    std::string name;
    FnSig sig;
    bool is_extern = false;  // C 符号（需在 QBE lowering 中映射 ABI）
    bool is_builtin = false; // QOT 内建（QotMirBuiltin id）
    int builtin_id = 0;
    Body body;
};

class MirModule {
public:
    explicit MirModule(TyInterner* types) : types_(types) {}

    TyInterner& types() { return *types_; }
    const TyInterner& types() const { return *types_; }

    FuncId add_user(const std::string& name, const FnSig& sig);
    FuncId add_extern(const std::string& name, const FnSig& sig);
    FuncId add_builtin(int builtin_id, const std::string& name, const FnSig& sig);

    FuncId find(const std::string& name) const;
    FuncDecl& func(FuncId id) { return funcs_[id.value]; }
    const FuncDecl& func(FuncId id) const { return funcs_[id.value]; }
    Body& body(FuncId id) { return funcs_[id.value].body; }
    const Body& body(FuncId id) const { return funcs_[id.value].body; }
    uint32_t count() const { return static_cast<uint32_t>(funcs_.size()); }

    FuncId entry{};
    void set_entry(FuncId id) { entry = id; }
    FuncId entry_id() const { return entry; }

    // deque：add_builtin 动态追加时保证 FuncDecl/Body 地址稳定（FnCtx::body 指针安全）
    std::deque<FuncDecl>& funcs() { return funcs_; }
    const std::deque<FuncDecl>& funcs() const { return funcs_; }

private:
    TyInterner* types_;
    std::deque<FuncDecl> funcs_;
    std::unordered_map<std::string, FuncId> by_name_;
};

// 构造一个空 body（entry bb0，local0 作为返回值槽）。
Body make_empty_body(FuncId func, const FnSig& sig);

}  // namespace qotc
