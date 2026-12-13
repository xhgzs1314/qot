#include "qotc/builtins.h"

#include <cstdlib>
#include <cstring>

namespace qotc {

namespace {

std::vector<std::string> splitArgs(const char* s) {
    std::vector<std::string> out;
    if (!s || !*s) return out;
    const char* begin = s;
    for (const char* p = s;; ++p) {
        if (*p == '|' || *p == '\0') {
            out.emplace_back(begin, (size_t)(p - begin));
            if (*p == '\0') break;
            begin = p + 1;
        }
    }
    return out;
}

}  // namespace

namespace {

bool noAliasEnv() {
    const char* v = std::getenv("QOT_NO_ALIAS");
    return v != nullptr && std::strcmp(v, "1") == 0;
}

std::unordered_set<std::string> buildSet(int flag, bool includeAliases) {
    std::unordered_set<std::string> s;
    if (flag == kGenFlagNative) {
        s.insert({"to_i32", "to_u32", "to_i64", "to_u64", "to_f32", "to_f64",
                  "to_any"});
    }
    const bool noAlias = noAliasEnv();
    for (int i = 0; i < kGenBuiltinCount; i++) {
        const GenBuiltin& e = kGenBuiltins[i];
        if ((e.flags & flag) == 0) continue;
        if (e.alias && (!includeAliases || noAlias)) continue;
        s.insert(e.name);
    }
    return s;
}

}  // namespace

const std::unordered_set<std::string>& aotBuiltinNames() {
    static const std::unordered_set<std::string> kSet = buildSet(kGenFlagNative, true);
    return kSet;
}

const std::unordered_set<std::string>& numericBuiltinNames() {
    static const std::unordered_set<std::string> kSet = buildSet(kGenFlagNumeric, false);
    return kSet;
}

const std::unordered_set<std::string>& allocFreeBuiltinNames() {
    static const std::unordered_set<std::string> kSet = buildSet(kGenFlagAllocFree, false);
    return kSet;
}

const std::unordered_set<std::string>& containerMutatorNames() {
    static const std::unordered_set<std::string> kSet =
        buildSet(kGenFlagMutatesContainer, false);
    return kSet;
}

const std::unordered_set<std::string>& callbackBuiltinNames() {
    static const std::unordered_set<std::string> kSet = buildSet(kGenFlagCallsBack, false);
    return kSet;
}

const char* aotBuiltinSymbol(const std::string& name) {
    // 【可鉴符】显式转换边界（qotc-only；不经过 builtins.toml 生成表）。
    static const char* const kNativeConverts[] = {
        "to_i32", "to_u32", "to_i64", "to_u64", "to_f32", "to_f64"};
    for (const char* c : kNativeConverts) {
        if (name == c) return c;
    }
    if (name == "to_any") return "identity";
    const bool noAlias = noAliasEnv();
    for (int i = 0; i < kGenBuiltinCount; i++) {
        const GenBuiltin& e = kGenBuiltins[i];
        if ((e.flags & kGenFlagNative) == 0) continue;
        if (e.alias && noAlias) continue;
        if (name == e.name) return e.native;
    }
    return nullptr;
}

std::vector<std::string> engineOfBuiltin(const std::string& name) {
    for (int i = 0; i < kGenBuiltinCount; i++) {
        const GenBuiltin& e = kGenBuiltins[i];
        if (name == e.name) return splitArgs(e.engines);
    }
    return std::vector<std::string>();
}

const std::unordered_map<std::string, BuiltinHint>& builtinTypeHints() {
    static const std::unordered_map<std::string, BuiltinHint> kMap = [] {
        const bool noAlias = std::getenv("QOT_NO_ALIAS") != nullptr &&
                             std::strcmp(std::getenv("QOT_NO_ALIAS"), "1") == 0;
        std::unordered_map<std::string, BuiltinHint> m;
        m.reserve((size_t)kGenBuiltinCount + 16);
        auto addConv = [&](const char* n, const char* ret) {
            BuiltinHint h;
            h.argc = 1;
            h.args = {"any"};
            h.ret = ret;
            m[n] = std::move(h);
        };
        addConv("to_i32", "number");
        addConv("to_u32", "number");
        addConv("to_i64", "number");
        addConv("to_u64", "number");
        addConv("to_f32", "number");
        addConv("to_f64", "number");
        addConv("to_any", "any");
        for (int i = 0; i < kGenBuiltinCount; i++) {
            const GenBuiltin& e = kGenBuiltins[i];
            if (e.alias && noAlias) continue;
            BuiltinHint h;
            h.argc = e.argc;
            h.args = splitArgs(e.args);
            h.ret = e.ret ? e.ret : "any";
            m[e.name] = std::move(h);
        }
        return m;
    }();
    return kMap;
}

}  // namespace qotc
