#include "qot/diag.h"

#include <sstream>

namespace qotc {

ErrorGuaranteed DiagCtxt::emit_error(const std::string& message, const std::string& code,
                                     SourceSpan span, const std::string& note) {
    std::lock_guard<std::mutex> lk(mu_);
    diags_.push_back(MirDiag{DiagSeverity::Error, code, message, span, note});
    ++error_count_;
    return ErrorGuaranteed();
}

bool DiagCtxt::emit_warning(const std::string& message, const std::string& code,
                            SourceSpan span, const std::string& note) {
    std::lock_guard<std::mutex> lk(mu_);
    if (suppress_warnings_) return false;
    diags_.push_back(MirDiag{DiagSeverity::Warning, code, message, span, note});
    ++warning_count_;
    return true;
}

ErrorGuaranteed DiagCtxt::emit_ice(const std::string& pass_name, const std::string& func_label,
                                   const std::string& detail, const std::string& dump) {
    std::lock_guard<std::mutex> lk(mu_);
    std::ostringstream msg;
    msg << "pass '" << pass_name << "' function '" << func_label << "': " << detail;
    diags_.push_back(MirDiag{DiagSeverity::Ice, "ICE", msg.str(), {}, dump});
    ++error_count_;
    return ErrorGuaranteed();
}

bool DiagCtxt::has_errors() const {
    std::lock_guard<std::mutex> lk(mu_);
    return error_count_ != 0;
}

uint32_t DiagCtxt::error_count() const {
    std::lock_guard<std::mutex> lk(mu_);
    return error_count_;
}

uint32_t DiagCtxt::warning_count() const {
    std::lock_guard<std::mutex> lk(mu_);
    return warning_count_;
}

std::vector<MirDiag> DiagCtxt::diagnostics() const {
    std::lock_guard<std::mutex> lk(mu_);
    return diags_;
}

void DiagCtxt::set_suppress_warnings(bool suppress) {
    std::lock_guard<std::mutex> lk(mu_);
    suppress_warnings_ = suppress;
}

bool DiagCtxt::warnings_suppressed() const {
    std::lock_guard<std::mutex> lk(mu_);
    return suppress_warnings_;
}

std::string DiagCtxt::render() const {
    std::lock_guard<std::mutex> lk(mu_);
    std::ostringstream out;
    for (const MirDiag& d : diags_) {
        if (d.severity == DiagSeverity::Ice) {
            out << "[内部错误] [" << d.code << "] " << d.message << "\n";
        } else if (d.severity == DiagSeverity::Error) {
            out << "[错误] [" << d.code << "] " << d.message;
            if (d.span.valid())
                out << " (行 " << d.span.line << ":" << d.span.col << ")";
            out << "\n";
        } else {
            out << "[警告] [" << d.code << "] " << d.message;
            if (d.span.valid())
                out << " (行 " << d.span.line << ":" << d.span.col << ")";
            out << "\n";
        }
        if (!d.note.empty()) {
            std::istringstream note(d.note);
            std::string line;
            while (std::getline(note, line)) out << "    " << line << "\n";
        }
    }
    return out.str();
}

void DiagCtxt::abort_if_errors() const {
    if (has_errors()) throw MirError(render());
}

}  // namespace qotc
