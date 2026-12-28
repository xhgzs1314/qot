#include "qot/passes.h"

#include <set>
#include <stdexcept>

namespace qotc {

void PassOptions::enable(const std::string& pass_name, bool on) {
    overrides_[pass_name] = on;
}

bool PassOptions::enabled(const PassInfo& info) const {
    if (info.policy == PassPolicy::Required) return true;
    auto it = overrides_.find(info.name);
    if (it != overrides_.end()) return it->second;
    return info.policy == PassPolicy::OptionalDefaultOn;
}

void PassManager::add(PassInfo info) {
    if (info.name.empty()) throw std::invalid_argument("PassManager: pass 名不能为空");
    if (!info.run) throw std::invalid_argument("PassManager: pass '" + info.name + "' 缺少 run 函数");
    for (const PassInfo& p : passes_) {
        if (p.name == info.name)
            throw std::invalid_argument("PassManager: 重复注册 pass '" + info.name + "'");
    }
    passes_.push_back(std::move(info));
}

std::vector<std::string> PassManager::registered_names() const {
    std::vector<std::string> names;
    names.reserve(passes_.size());
    for (const PassInfo& p : passes_) names.push_back(p.name);
    return names;
}

PassRunResult PassManager::run(PassContext& ctx, Body& body, const PassOptions& opts) const {
    PassRunResult res;
    std::set<std::string> done;
    for (const PassInfo& p : passes_) {
        if (!opts.enabled(p)) continue;
        for (const std::string& dep : p.after) {
            if (done.count(dep) == 0) {
                res.failed_pass = p.name;
                res.error = "after 约束未满足: pass '" + p.name + "' 依赖 '" + dep +
                            "'，但它尚未执行或未启用";
                if (ctx.diag) {
                    ctx.diag->emit_ice(p.name, "pass-manager", res.error, "");
                }
                return res;
            }
        }
        p.run(ctx, body);
        VerifyOptions vopts;
        vopts.types = ctx.types;
        vopts.module = ctx.module;
        res.verify = verify_body(body, p.name, body.phase, ctx.diag, vopts);
        if (!res.verify.ok()) {
            res.failed_pass = p.name;
            res.error = "pass '" + p.name + "' 之后的 verify_body 失败";
            if (!res.verify.errors.empty()) {
                res.error += ": " + res.verify.errors.front().message;
            }
            return res;
        }
        done.insert(p.name);
        res.executed.push_back(p.name);
    }
    return res;
}

}  // namespace qotc
