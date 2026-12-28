// require 内联（qotc）—— 逐字符复刻 require_inliner.RequireInliner。
//
// 输出契约：inline_file 的返回文本与 Python 侧**逐字节一致**（含行尾、
// 注释块、字符串转义）。这是 AOT 前端的第一道工序。
// 【S2 · 去 hoist】顶层函数不再物理前置（旧 hoistTopLevelFuncs 已删除）：
// 前向调用由 Sema 的签名表 + AOT 的符号绑定承担，合并单元保持源文件
// 书写顺序 —— 模块顶层 var 因此在函数声明前就位。
#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace qotc {

class Inliner {
  public:
    // 递归内联（含模块登记与 `##` 改写；不再移动顶层函数）。
    std::string inlineFile(const std::string& filePath);

    // 模块名 → 导出名集合（仅用于 `mod##name` 改写）。
    const std::unordered_map<std::string, std::unordered_set<std::string>>& exportsByModule()
        const {
        return exports_;
    }

    // 顶层名 → 所属模块（P6.7）：与 Python RequireInliner 的 module_of 同口径，
    // 供 split TU 分组使用（不进 —— 主文件的名字不登记，按 "main" 兜底）。
    const std::unordered_map<std::string, std::string>& moduleOf() const {
        return moduleOf_;
    }

  private:
    struct RequireLine {
        int lineNum;  // 1-based
        std::string modulePath;
    };

    void setBasePath(const std::string& filePath);
    std::optional<std::string> resolveQotPath(const std::string& moduleName,
                                              const std::string* currentFile) const;
    std::string processContent(const std::string& content, const std::string* currentFile);
    std::optional<std::string> inlineModule(const std::string& modulePath,
                                            const std::string* currentFile);
    std::string replaceModuleCallsMulti(const std::string& content) const;

    std::string basePath_;
    std::unordered_set<std::string> processedModules_;
    std::vector<std::string> processingStack_;
    std::unordered_map<std::string, std::unordered_set<std::string>> exports_;
    std::unordered_map<std::string, std::string> moduleOf_;
};

}  // namespace qotc
