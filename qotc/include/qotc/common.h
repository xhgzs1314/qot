// QOT 编译器（qotc）—— 基础类型：诊断、源文件、Python 兼容格式化。
//
// 设计约束（见 docs/QOT编译器C++化重构方案.md）：
//   * 诊断文本必须与 Python error_system.py 逐字符一致；
//   * 源文件按「换行归一化 + 严格 UTF-8」读入，列号按 Unicode 码点计
//     （Python 的 lexpos 是字符索引，不是字节偏移）；
//   * 浮点格式化必须复刻 Python repr(float)（shortest round-trip + 定点/指数
//     切换规则），因为 C 源与 .qtc 都依赖它。
#pragma once

#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

namespace qotc {

// ---------------------------------------------------------------- 诊断
// 数值与 Python error_system.ErrorLevel 一致。
enum class Level : int { Debug = 0, Info = 1, Warning = 2, Error = 3, Fatal = 4 };

struct Diag {
    int code = 4000;
    Level level = Level::Error;
    std::string message;
    std::string file;
    int line = 0;
    int col = 0;             // 1-based；0 = 不打印列指针
    std::string sourceLine;  // 非空才打印源行块
    std::string format(bool color) const;
};

// 致命/可捕获的编译错误。顶层捕获后打印 + exit(1)（与 Python
// ErrorHandler._quit_on_error 语义一致）。
struct CompileError : std::exception {
    Diag diag;
    explicit CompileError(Diag d) : diag(std::move(d)) {}
    const char* what() const noexcept override { return diag.message.c_str(); }
};

// ---------------------------------------------------------------- 源文件
// 一次性读入 + 严格 UTF-8 解码 + 换行归一化（\r\n / \r -> \n，与 Python 文本
// 模式一致），并提供「码点 -> 字节偏移」映射与行表。
class SourceFile {
  public:
    bool load(const std::string& path, Diag* err);
    static bool fromText(const std::string& rawUtf8, const std::string& path,
                         SourceFile* out, Diag* err);

    const std::string& path() const { return path_; }
    const std::string& text() const { return text_; }
    const std::vector<char32_t>& cps() const { return cps_; }
    const std::vector<uint32_t>& cpByte() const { return cpByte_; }
    size_t size() const { return cps_.size(); }

    // 取第 line1 行（1-based）的源码文本（不含换行）；越界返回空串。
    std::string lineText(int line1) const;
    // 码点位置 -> 1-based 行号（用于把 lexpos 换算成 line）。
    int lineOfCp(size_t cpIndex) const;

  private:
    std::string path_;
    std::string text_;
    std::vector<char32_t> cps_;
    std::vector<uint32_t> cpByte_;
    std::vector<uint32_t> lineStart_;  // 每行起始字节偏移
};

// ---------------------------------------------------------------- 格式化
// Python repr(float)：shortest round-trip，decpt<=-4 或 decpt>16 用指数形式。
std::string pyReprDouble(double v);
// Python repr(int)（QOT 侧整数为 int64）。
std::string pyReprInt(int64_t v);
// 对拍输出用的安全转义：\\ \t \n \r 与 <0x20 / 0x7F 的 \xHH。
std::string escapeForDump(const std::string& s);

// UTF-8 追加一个码点（调用方保证 cp 合法）。
void appendUtf8(std::string* out, char32_t cp);

}  // namespace qotc
