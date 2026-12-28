// 诊断与错误令牌：ErrorGuaranteed 只能由 DiagCtxt::emit_error / emit_ice 产生。
#pragma once

#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace qotc {

struct SourceSpan {
    uint32_t file = 0;
    uint32_t line = 0;
    uint32_t col = 0;
    uint32_t offset = 0;
    uint32_t length = 0;

    bool valid() const { return line != 0; }
};

enum class DiagSeverity : uint8_t { Error, Warning, Ice };

struct MirDiag {
    DiagSeverity severity = DiagSeverity::Error;
    std::string code;
    std::string message;
    SourceSpan span;
    std::string note;
};

// 不可从外部构造的错误令牌：下游只有拿到它才允许走降级/继续路径。
struct ErrorGuaranteed {
public:
    ErrorGuaranteed(const ErrorGuaranteed&) = default;
    ErrorGuaranteed& operator=(const ErrorGuaranteed&) = default;

private:
    ErrorGuaranteed() = default;
    friend class DiagCtxt;
};

// 注意：旧管线在 qotc/common.h 定义了 qotc::CompileError / qotc::Diag；
// 新子系统使用独立名字避免两套头同 TU 包含时重定义（后续旧管线退场后统一）。
struct MirError : std::runtime_error {
    explicit MirError(const std::string& what) : std::runtime_error(what) {}
};

class DiagCtxt {
public:
    ErrorGuaranteed emit_error(const std::string& message, const std::string& code = "E0001",
                               SourceSpan span = {}, const std::string& note = "");
    // warning 可以按策略被抑制；绝不抑制 error/ice。
    bool emit_warning(const std::string& message, const std::string& code = "W0001",
                      SourceSpan span = {}, const std::string& note = "");
    // 验证器/ICE 诊断：含 pass 名、函数、细节与 MIR dump（note）。
    ErrorGuaranteed emit_ice(const std::string& pass_name, const std::string& func_label,
                             const std::string& detail, const std::string& dump = "");

    bool has_errors() const;
    uint32_t error_count() const;
    uint32_t warning_count() const;
    std::vector<MirDiag> diagnostics() const;

    void set_suppress_warnings(bool suppress);
    bool warnings_suppressed() const;

    std::string render() const;
    void abort_if_errors() const;

private:
    mutable std::mutex mu_;
    std::vector<MirDiag> diags_;
    uint32_t error_count_ = 0;
    uint32_t warning_count_ = 0;
    bool suppress_warnings_ = false;
};

}  // namespace qotc
