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
    int builtin_name_id = -1;  // QMIR_BI_BY_NAME 的编译期内建 id（kMirBuiltins 下标）
    // 用户可见形参个数（sig.params 末尾追加 2 个隐藏 Any 形参：genv / cenv）。
    uint32_t user_params = 0;
    // 默认参数/可变参数糖（parser 影子字段；相对 user_params 下标，含方法 this）。
    // param_required < 0 表示无糖（传统实参容错）。
    int32_t param_required = -1;
    int32_t param_rest_idx = -1;
    bool is_specialized = false;  // pass_specialize_module 产出的受控单态化实例
    Body body;
};

struct ClassMeta {
    std::string name;
    std::vector<std::string> fields;                        // 声明顺序 = 字段偏移
    std::vector<std::pair<std::string, FuncId>> methods;    // 不含 init
    FuncId ctor{};
};

class MirModule {
public:
    explicit MirModule(TyInterner* types);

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

    // 全局字段号 / 方法号（协议方法号固定在前，见 QotMirProtoMid）。
    int32_t intern_field(const std::string& name);
    int32_t intern_method(const std::string& name);
    int32_t field_id(const std::string& name) const;
    int32_t method_id(const std::string& name) const;

    FuncId entry{};
    void set_entry(FuncId id) { entry = id; }
    FuncId entry_id() const { return entry; }

    // 顶层全局变量槽数（main 入口创建根 Env 的长度）。
    uint32_t global_count = 0;
    std::vector<std::string> field_names;
    std::vector<std::string> method_names;
    std::vector<ClassMeta> classes;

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
