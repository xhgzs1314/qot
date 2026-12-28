// PassManager：Required/Optional + after 顺序约束 + 每个 pass 后强制 verify_body。
// 所有开关走 PassManager 的 Optional 配置，不新增 QOT_NO_* 环境变量语义开关。
#pragma once

#include <map>
#include <string>
#include <vector>

#include "qot/diag.h"
#include "qot/mir.h"
#include "qot/ty.h"
#include "qot/verify.h"

namespace qotc {

enum class PassPolicy : uint8_t {
    Required,
    OptionalDefaultOn,
    OptionalDefaultOff,
};

class MirModule;

struct PassContext {
    DiagCtxt* diag = nullptr;
    const TyInterner* types = nullptr;
    const MirModule* module = nullptr;  // 供 inline 等跨函数 pass 读取被调者 Body
};

using PassFn = void (*)(PassContext&, Body&);

struct PassInfo {
    std::string name;
    PassPolicy policy = PassPolicy::Required;
    std::vector<std::string> after;  // 必须先执行完成的 pass 名
    PassFn run = nullptr;
};

class PassOptions {
public:
    // 仅对 Optional pass 生效；Required 不可关闭。
    void enable(const std::string& pass_name, bool on);
    // 返回该 pass 是否被启用。
    bool enabled(const PassInfo& info) const;

private:
    std::map<std::string, bool> overrides_;
};

struct PassRunResult {
    bool ok() const { return failed_pass.empty(); }
    std::string failed_pass;
    std::string error;
    VerifyResult verify;
    std::vector<std::string> executed;
};

class PassManager {
public:
    // 重复名字或空函数直接抛出 std::invalid_argument（注册期即失败）。
    void add(PassInfo info);
    const std::vector<PassInfo>& passes() const { return passes_; }
    std::vector<std::string> registered_names() const;

    // 按注册顺序执行启用的 pass；每个 pass 之前检查 after；执行后强制 verify_body。
    // 任一约束不满足或 verify 失败即停止并返回失败结果（若 ctx.diag 非空则已产生 ICE 诊断）。
    PassRunResult run(PassContext& ctx, Body& body, const PassOptions& opts = PassOptions()) const;

private:
    std::vector<PassInfo> passes_;
};

}  // namespace qotc
