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
