// 函数级磁盘缓存实现（设计 §7.3 第二级，键走 qmodFuncKey）。
#include "qot/qfunc_cache.h"

#include "qot/mir.h"
#include "qot/mir_module.h"
#include "qot/qmod.h"
#include "qot/ty.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace qotc {
namespace {

constexpr uint64_t kFuncCacheFingerprint = 0x51464E4336323333ULL;  // "QFNC6233"（第10轮静态非堆分类 + 运行时热路径）

void hashStr(uint64_t& h, const std::string& s) {
    h = qmodHashBytes(s.data(), s.size()) * 1099511628211ULL ^ h;
}
void hashU64(uint64_t& h, uint64_t v) {
    h = qmodHashBytes(&v, sizeof(v)) * 1099511628211ULL ^ h;
}

std::string hexKey(uint64_t v) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)v);
    return buf;
}

std::string cachePath(uint64_t key) {
    return qmodCacheRoot() + "/qfunc/" + hexKey(key) + ".s";
}

}  // namespace

uint64_t qfuncMirHash(const MirModule& mod, const FuncDecl& fd, uint32_t fid,
                      const std::string& target, uint64_t depIfaceHash, uint32_t flags) {
    uint64_t h = 14695981039346656037ULL;
    hashU64(h, kFuncCacheFingerprint);
    hashStr(h, target);
    hashU64(h, depIfaceHash);
    hashU64(h, flags);
    hashU64(h, fid);
    hashStr(h, fd.name);
    hashU64(h, fd.user_params);
    hashU64(h, static_cast<uint64_t>(fd.param_required));
    hashU64(h, static_cast<uint64_t>(fd.param_rest_idx));
    hashU64(h, fd.is_specialized ? 1 : 0);
    hashU64(h, mod.global_count);
    hashU64(h, mod.entry.value);
    hashU64(h, mod.classes.size());
    hashU64(h, mod.field_names.size());
    hashU64(h, mod.method_names.size());
    for (const auto& s : mod.field_names) hashStr(h, s);
    for (const auto& s : mod.method_names) hashStr(h, s);
    hashU64(h, fd.sig.params.size());
    hashStr(h, ty_to_string(fd.sig.ret));
    for (Ty p : fd.sig.params) hashStr(h, ty_to_string(p));
    hashStr(h, dump_body(fd.body));
    return h;
}

uint64_t qfuncCacheKey(uint64_t func_mir_hash, uint64_t dep_interface_hash) {
    return qmodFuncKey(func_mir_hash, dep_interface_hash);
}

bool qfuncCacheLoad(uint64_t key, std::string& asmText) {
    std::ifstream f(cachePath(key), std::ios::binary);
    if (!f) return false;
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (s.empty() || s.find("function") == std::string::npos) return false;
    asmText = std::move(s);
    return true;
}

bool qfuncCacheStore(uint64_t key, const std::string& asmText) {
    const std::string path = cachePath(key);
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    if (ec) return false;
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(asmText.data(), static_cast<std::streamsize>(asmText.size()));
        if (!f.good()) return false;
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

}  // namespace qotc
