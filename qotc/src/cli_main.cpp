#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <functional>
#include <thread>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>     // getpid / fork / exec
#endif

#include "qotc/ast.h"
#include "qotc/astopt.h"
#include "qotc/bytecode.h"
#include "qotc/cgen.h"
#include "qotc/hash.h"
#include "qotc/lir.h"
#include "qotc/lir2.h"
#include "qotc/lir_passes.h"
#include "qotc/lower.h"
#include "qotc/common.h"
#include "qot_error_contract.h"   // 错误码单一真源（QOT_ERR_COMPILE 等）
#include "qotc/inliner.h"
#include "qotc/lexer.h"
#include "qotc/macro.h"
#include "qotc/native.h"
#include "qotc/parser.h"
#include "qotc/proto.h"
#include "qotc/sema.h"
#include "qot/mir_driver.h"

#include "qbe_lib.h"  // vendored QBE 1.3 library API (qbe_compile_mem)

namespace {

using namespace qotc;

void usage() {
    std::printf(
        "qotc 0.1.0 -- QOT 编译器\n"
        "用法:\n"
        "  qotc run <源.qot> [--stage=auto] [--inline] [--opt] [--no-color]\n"
        "  qotc build <源.qot> [-o 输出.exe] [--native] [--dev] [--no-cache] [-v] [--safe]\n"
        "  qotc --in=<file.qot> --emit=tokens|ast|astopt|qtc|lir|cpp|asm|cppsplit|merged\n"
        "       [--out=<file|dir>] [--sema] [--opt] [--inline] [--dll] [--safe]\n"
        "       [--stage=auto|lower|inline|promote|f64|peeph|unbox|passes|ssa] [--no-color]\n"
        "  qotc --version | --help\n"
        "说明:\n"
        "  --emit=tokens  输出词法 token 序列（对拍基线，见 qotc/tools/tokens_py.py）\n"
        "  --emit=ast     解析 AST（--sema 附带语义检查）\n"
        "  --emit=astopt  strip + astcomopt 后的 AST（--opt 路径对拍）\n"
        "  --emit=qtc     .qtc 字节码（--opt 启用 astcomopt，--inline 内联 require）\n"
        "  --emit=lir     LIR（--stage=auto|lower|inline|promote|f64|peeph|unbox|\n"
        "                 passes|ssa；auto = 生产全链 + 递归函数回滚，`qotc run` 缺省档）\n"
        "  --emit=cpp     自包含 C++ 源（生产管线全链；--dll 发宿主导出桥）\n"
        "  --emit=asm     x64 GAS 汇编（native 后端，生产管线全链）\n"
        "  --emit=exe     直接产可执行文件（--out=<x.exe>；[--native] 走 x64 后端，\n"
        "                 缺省 C 后端 + g++；[--rt-dir=DIR] 运行时资源目录，缺省\n"
        "                 <qotc>/runtime；[--gui|--no-gui] 覆盖 GUI 自动探测；\n"
        "                 源含 require 时自动内联，多文件工程零参数可直接编）\n"
        "  --emit=cppsplit 切分 TU 包（--out=<目录>：qot_parts.h + *_gen.cpp）\n"
        "  --emit=merged  require 内联后的单文件文本\n"
        "  --safe        安全档：保留完整运行时检查（等价 v3 之前的生成代码）；\n"
        "                缺省为裸档：静态可证类型上直接裸操作，其余仍走通用语义。\n"
        "                环境变量 QOT_SAFE=1 与 --safe 等价。\n");
}

std::string tokenValue(const Token& t) {
    switch (t.type) {
        case Tok::Number:
            if (t.isFloat) return "f:" + pyReprDouble(t.fval);
            return "i:" + (t.intBig ? t.intText : pyReprInt(t.ival));
        case Tok::String:
            return "s:" + escapeForDump(t.text);
        case Tok::Bytes:
            return "b:" + escapeForDump(t.text);
        case Tok::Bool:
            return "bool:" + t.text;
        case Tok::Null:
        case Tok::Eof:
            return std::string();
        default:
            return escapeForDump(t.text);
    }
}

// 自检：读每行 16 位 hex（double 的 bit pattern），输出 "hex<TAB>repr"。
int selftestPyfmt(const std::string& in, const std::string& out) {
    std::FILE* fi = std::fopen(in.c_str(), "rb");
    if (!fi) {
        std::fprintf(stderr, "无法读取: %s\n", in.c_str());
        return 1;
    }
    std::FILE* fo = out.empty() ? stdout : std::fopen(out.c_str(), "wb");
    if (!fo) {
        std::fclose(fi);
        std::fprintf(stderr, "无法写入: %s\n", out.c_str());
        return 1;
    }
    char line[128];
    while (std::fgets(line, sizeof(line), fi)) {
        std::string h;
        for (const char* p = line; *p; ++p) {
            if (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t') continue;
            h.push_back(*p);
        }
        if (h.empty()) continue;
        const uint64_t bits = std::strtoull(h.c_str(), nullptr, 16);
        double v = 0.0;
        std::memcpy(&v, &bits, sizeof(v));
        const std::string l = h + "\t" + pyReprDouble(v) + "\n";
        std::fwrite(l.data(), 1, l.size(), fo);
    }
    if (fo != stdout) std::fclose(fo);
    std::fclose(fi);
    return 0;
}

// 自检：vendored QBE 库内嵌在 qotc.exe 中可直接生成 amd64_win 汇编，
// 坏 IL 不退出进程并返回诊断，随后仍可恢复成功编译。
int selftestQbe(const std::string& out) {
    const char* src =
        "export function w $add(w %a, w %b) {\n"
        "@start\n"
        "\t%c =w add %a, %b\n"
        "\tret %c\n"
        "}\n";
    char* asmtext = nullptr;
    size_t len = 0;
    char err[512];
    err[0] = 0;
    const int rc = qbe_compile_mem(src, std::strlen(src), "amd64_win", &asmtext, &len,
                                   err, sizeof err);
    if (rc != 0 || asmtext == nullptr) {
        std::fprintf(stderr, "qbe selftest: compile failed rc=%d err=%s\n", rc, err);
        return 1;
    }
    const std::string text(asmtext, len);
    if (text.find(".seh_proc add") == std::string::npos ||
        text.find("endbr64") == std::string::npos) {
        qbe_free(asmtext);
        std::fprintf(stderr, "qbe selftest: output missing SEH prologue\n");
        return 1;
    }
    qbe_free(asmtext);

    char* badout = nullptr;
    size_t badlen = 0;
    char err2[512];
    err2[0] = 0;
    const int brc = qbe_compile_mem("function w $f( {", 17, "amd64_win", &badout,
                                    &badlen, err2, sizeof err2);
    if (brc == 0 || err2[0] == '\0') {
        if (badout) qbe_free(badout);
        std::fprintf(stderr, "qbe selftest: invalid IL was accepted\n");
        return 1;
    }
    // 错误恢复：失败后仍可正常编译。
    char* asm2 = nullptr;
    size_t len2 = 0;
    char err3[512];
    const int rc2 = qbe_compile_mem(src, std::strlen(src), "amd64_sysv", &asm2, &len2,
                                    err3, sizeof err3);
    if (rc2 != 0 || asm2 == nullptr || len2 == 0) {
        std::fprintf(stderr, "qbe selftest: recovery compile failed: %s\n", err3);
        if (asm2) qbe_free(asm2);
        return 1;
    }
    if (!out.empty()) {
        std::FILE* f = std::fopen(out.c_str(), "wb");
        if (!f) {
            qbe_free(asm2);
            std::fprintf(stderr, "qbe selftest: cannot write %s\n", out.c_str());
            return 1;
        }
        std::fwrite(asm2, 1, len2, f);
        std::fclose(f);
    }
    std::printf("qbe selftest ok (win=%zu bytes, sysv=%zu bytes)\n", len, len2);
    qbe_free(asm2);
    return 0;
}

// 复刻 parse_oning_gram 的 extract_line_number（解析 "行 N" 前缀）。
int extractLineNumber(const std::string& msg) {
    std::string rest;
    const size_t withSpace = msg.find("行 ");
    if (withSpace != std::string::npos) {
        rest = msg.substr(withSpace + 4);  // "行 " 的 UTF-8 长度
    } else {
        const size_t bare = msg.find("行");
        if (bare == std::string::npos) return 0;
        rest = msg.substr(bare + 3);
    }
    const size_t sp = rest.find(' ');
    if (sp != std::string::npos) rest = rest.substr(0, sp);
    const size_t dash = rest.find(" -");
    if (dash != std::string::npos) rest = rest.substr(0, dash);
    try {
        return std::stoi(rest);
    } catch (...) {
        return 0;
    }
}

// 相位计时（QOT_DBG_TIME=1，stderr）——中端性能账本的唯一真相源。
bool dbgTimeOn() {
    static const bool on = [] {
        const char* v = std::getenv("QOT_DBG_TIME");
        return v != nullptr && std::strcmp(v, "1") == 0;
    }();
    return on;
}

void dbgPhase(const char* name, std::chrono::steady_clock::time_point t0) {
    if (!dbgTimeOn()) return;
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr, "[time] %-12s %8.2f ms\n", name, ms);
}

// 语义诊断的落盘口径（错误契约见 qot_error_contract.h）：
//   * fatal（静态可判、必然编译不出东西）→ [错误] [4000] + 调用方 return 1；
//   * 非 fatal（软检查）→ [警告] [2000]，编译继续。
// 旧实现一律打成 [警告] [2000]，于是「编译确实失败」的用例在 stderr 里看到的
// 是警告 —— 与 QOT_ERR_COMPILE=4000 / 退出码分区的契约不符。
void printSemaWarnings(std::vector<std::string> errors, const std::string& file,
                       bool fatal) {
    std::stable_sort(errors.begin(), errors.end(),
                     [](const std::string& a, const std::string& b) {
                         return extractLineNumber(a) < extractLineNumber(b);
                     });
    const char* color = fatal ? "\033[31m" : "\033[33m";
    for (const std::string& msg : errors) {
        Diag d;
        d.code = fatal ? QOT_ERR_COMPILE : QOT_ERR_LEX;
        d.level = fatal ? Level::Error : Level::Warning;
        d.message = msg;
        d.file = file;
        d.line = 0;
        std::fprintf(stderr, "%s%s\033[0m\n", color, d.format(false).c_str());
    }
}

std::string dirOf(const std::string& path) {
    const size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) return std::string(".");
    if (pos == 0) return path.substr(0, 1);
    return path.substr(0, pos);
}

int emitMerged(const std::string& in, const std::string& out) {
    Inliner inliner;
    std::string text;
    try {
        text = inliner.inlineFile(in);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    std::FILE* f = out.empty() ? stdout : std::fopen(out.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "无法写入输出文件: %s\n", out.c_str());
        return 1;
    }
    std::fwrite(text.data(), 1, text.size(), f);
    if (f != stdout) std::fclose(f);
    return 0;
}

int emitAst(const SourceFile& src, const std::string& out, bool color, bool runSema) {
    std::FILE* f = out.empty() ? stdout : std::fopen(out.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "无法写入输出文件: %s\n", out.c_str());
        return 1;
    }
    Ast ast;
    Parser parser(src, &ast);
    try {
        const uint32_t root = parser.parseProgram();
        bool failed = false;
        if (runSema) {
            Sema sema(&ast, dirOf(src.path()), src.path());
            if (!sema.analyze(root, /*moduleUnit=*/false)) {
                printSemaWarnings(sema.errors(), src.path(), sema.fatal());
                if (sema.fatal()) failed = true;
            }
        }
        if (failed) {
            const std::string line = "#ERROR\t1000\tSEMA_FATAL\n";
            std::fwrite(line.data(), 1, line.size(), f);
            if (f != stdout) std::fclose(f);
            return 1;
        }
        const std::string text = ast.dump(root, /*withLine=*/true);
        std::fwrite(text.data(), 1, text.size(), f);
        if (f != stdout) std::fclose(f);
        return 0;
    } catch (const CompileError& e) {
        const std::string line = "#ERROR\t" + std::to_string(e.diag.code) + "\t" +
                                 escapeForDump(e.diag.message) + "\n";
        std::fwrite(line.data(), 1, line.size(), f);
        std::fprintf(stderr, "%s\n", e.diag.format(color).c_str());
        if (f != stdout) std::fclose(f);
        return 2;
    }
}

// --emit=astopt：strip 后 AST + astcomopt 的规范 dump（对拍 qotc/tools/astopt_py.py）。
int emitAstopt(const std::string& in, const std::string& out, bool inlineMode, bool color) {
    SourceFile src;
    Diag err;
    if (inlineMode) {
        Inliner inliner;
        std::string text;
        try {
            text = inliner.inlineFile(in);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
            return 1;
        }
        if (!SourceFile::fromText(text, in, &src, &err)) {
            std::fprintf(stderr, "%s\n", err.format(color).c_str());
            return 1;
        }
    } else {
        if (!src.load(in, &err)) {
            std::fprintf(stderr, "%s\n", err.format(color).c_str());
            return 1;
        }
    }
    Ast ast;
    Parser parser(src, &ast);
    try {
        uint32_t root = parser.parseProgram();
        Sema sema(&ast, dirOf(in), in);
        if (!sema.analyze(root, /*moduleUnit=*/false)) {
            printSemaWarnings(sema.errors(), in, sema.fatal());
            if (sema.fatal()) {
                if (!out.empty()) {
                    std::FILE* f = std::fopen(out.c_str(), "wb");
                    if (f) {
                        const char marker[] = "#ERROR\n";
                        std::fwrite(marker, 1, sizeof(marker) - 1, f);
                        std::fclose(f);
                    }
                }
                return 1;
            }
        }
        MacroExpander macro(&ast, in);
        root = macro.expand(root);
        ProtoBinder binder(&ast);
        root = binder.bind(root);
        const Slot r = optimizeAst(&ast, root);
        std::string text;
        if (r.tag == Slot::Tag::Null) {
            text = "null\n";
        } else if (r.tag == Slot::Tag::Node) {
            text = ast.dump(r.idx, /*withLine=*/false);
        } else {
            std::fprintf(stderr, "astopt: 非法根节点\n");
            return 2;
        }
        std::FILE* f = out.empty() ? stdout : std::fopen(out.c_str(), "wb");
        if (!f) {
            std::fprintf(stderr, "无法写入输出文件: %s\n", out.c_str());
            return 1;
        }
        std::fwrite(text.data(), 1, text.size(), f);
        if (f != stdout) std::fclose(f);
        return 0;
    } catch (const CompileError& e) {
        if (!out.empty()) {
            std::FILE* f = std::fopen(out.c_str(), "wb");
            if (f) {
                const char marker[] = "#ERROR\n";
                std::fwrite(marker, 1, sizeof(marker) - 1, f);
                std::fclose(f);
            }
        }
        std::fprintf(stderr, "%s\n", e.diag.format(color).c_str());
        return 2;
    }
}

int emitQtc(const std::string& in, const std::string& out, bool opt, bool inlineMode,
            bool color) {
    SourceFile src;
    Diag err;
    if (inlineMode) {
        Inliner inliner;
        std::string text;
        try {
            text = inliner.inlineFile(in);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
            return 1;
        }
        if (!SourceFile::fromText(text, in, &src, &err)) {
            std::fprintf(stderr, "%s\n", err.format(color).c_str());
            return 1;
        }
    } else {
        if (!src.load(in, &err)) {
            std::fprintf(stderr, "%s\n", err.format(color).c_str());
            return 1;
        }
    }
    if (src.text().empty()) {
        Diag d;
        d.code = 4000;
        d.level = Level::Error;
        d.message = "脚本内容为空";
        d.file = in;
        std::fprintf(stderr, "%s\n", d.format(color).c_str());
        return 1;
    }
    Ast ast;
    Parser parser(src, &ast);
    try {
        uint32_t root = parser.parseProgram();
        Sema sema(&ast, dirOf(in), in);
        if (!sema.analyze(root, /*moduleUnit=*/false)) {
            printSemaWarnings(sema.errors(), in, sema.fatal());
            if (sema.fatal()) return 1;
        }
        // 宏展开（无宏节点时快路径原样返回）。
        MacroExpander macro(&ast, in);
        root = macro.expand(root);
        // 协议绑定（无类/无 dunder 时原样返回）。
        ProtoBinder binder(&ast);
        root = binder.bind(root);
        // astcomopt（--opt）：与 Python `strip → optimize_ast` 同一挂点。
        bool nullRoot = false;
        if (opt) {
            const Slot r = optimizeAst(&ast, root);
            if (r.tag == Slot::Tag::Null) {
                nullRoot = true;
            } else if (r.tag == Slot::Tag::Node) {
                root = r.idx;
            }
        }
        std::string blob;
        if (nullRoot) {
            // Python：optimize_ast 返回 None → compile_ast(None) → 单条 PUSH_CONST None。
            auto code = std::make_shared<VmCode>();
            VmInstr push;
            push.op = VM_PUSH_CONST;
            push.kind = VmInstr::ArgKind::None;
            code->instructions.push_back(push);
            code->sourceFile = in;
            blob = serializeQtc(code, canAggressiveOptimize(code), in);
        } else {
            BytecodeCompiler compiler(&ast);
            auto code = compiler.compileAst(root, in);
            const bool aggressive = canAggressiveOptimize(code);
            blob = serializeQtc(code, aggressive, in);
        }
        std::FILE* f = out.empty() ? stdout : std::fopen(out.c_str(), "wb");
        if (!f) {
            std::fprintf(stderr, "无法写入输出文件: %s\n", out.c_str());
            return 1;
        }
        std::fwrite(blob.data(), 1, blob.size(), f);
        if (f != stdout) std::fclose(f);
        return 0;
    } catch (const CompileError& e) {
        std::fprintf(stderr, "%s\n", e.diag.format(color).c_str());
        return 2;
    }
}

// --emit=lir：AST → 字节码 → LIR（--stage 选择管线深度）。
// noOut：只跑管线不落产物（--emit=none --stage=... 的性能计时入口）。
int emitLir(const std::string& in, const std::string& out, bool opt, bool inlineMode,
            bool color, const std::string& stage, bool binary, bool noOut = false,
            std::shared_ptr<LirProgram>* outProg = nullptr) {
    auto tPhase = std::chrono::steady_clock::now();
    SourceFile src;
    Diag err;
    // 先判存在：inline 路径（`qotc run` 恒走这条）由 Inliner 读文件，缺文件时
    // 它会返回空文本，于是下游把「文件不存在」报成 `[1000] 意外的代码结束`
    // —— 诊断指错了地方。这里前置成 [3001]（与 --emit=* 的非 inline 路径同码）。
    {
        std::error_code ec;
        if (!std::filesystem::exists(in, ec) || ec) {
            Diag d;
            d.code = QOT_ERR_FILE_NOT_FOUND;
            d.level = Level::Error;
            d.message = "文件不存在: " + in;
            d.file = in;
            std::fprintf(stderr, "%s\n", d.format(color).c_str());
            return 1;
        }
    }
    if (inlineMode) {
        Inliner inliner;
        std::string text;
        try {
            text = inliner.inlineFile(in);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
            return 1;
        }
        if (!SourceFile::fromText(text, in, &src, &err)) {
            std::fprintf(stderr, "%s\n", err.format(color).c_str());
            return 1;
        }
    } else {
        if (!src.load(in, &err)) {
            std::fprintf(stderr, "%s\n", err.format(color).c_str());
            return 1;
        }
    }
    dbgPhase("read", tPhase);
    Ast ast;
    Parser parser(src, &ast);
    try {
        tPhase = std::chrono::steady_clock::now();
        uint32_t root = parser.parseProgram();
        Sema sema(&ast, dirOf(in), in);
        if (!sema.analyze(root, /*moduleUnit=*/false)) {
            printSemaWarnings(sema.errors(), in, sema.fatal());
            if (sema.fatal()) return 1;
        }
        MacroExpander macro(&ast, in);
        root = macro.expand(root);
        ProtoBinder binder(&ast);
        root = binder.bind(root);
        bool nullRoot = false;
        if (opt) {
            const Slot r = optimizeAst(&ast, root);
            if (r.tag == Slot::Tag::Null) {
                nullRoot = true;
            } else if (r.tag == Slot::Tag::Node) {
                root = r.idx;
            }
        }
        dbgPhase("front", tPhase);
        std::shared_ptr<VmCode> code;
        tPhase = std::chrono::steady_clock::now();
        if (nullRoot) {
            code = std::make_shared<VmCode>();
            VmInstr push;
            push.op = VM_PUSH_CONST;
            push.kind = VmInstr::ArgKind::None;
            code->instructions.push_back(push);
            code->sourceFile = in;
        } else {
            BytecodeCompiler compiler(&ast);
            code = compiler.compileAst(root, in);
        }
        dbgPhase("bytecode", tPhase);
        tPhase = std::chrono::steady_clock::now();
        std::shared_ptr<LirProgram> prog = lowerProgram(code);
        dbgPhase("lower", tPhase);
        // 逐 pass 计时的包装（--stage=passes/ssa 是性能账本的主口径）。
        const auto P = [&](const char* nm, const std::function<void()>& fn) {
            const auto s = std::chrono::steady_clock::now();
            fn();
            dbgPhase(nm, s);
        };
        // Python optimize_f64 收尾自检（失败即抛，两侧一致不产产物）。
        const auto selfCheckLir = [&] {
            const std::vector<std::string> errs = prog->verify();
            if (errs.empty()) return;
            std::string first5;
            const int m = (int)std::min<size_t>(5, errs.size());
            for (int k = 0; k < m; k++) {
                if (k) first5 += "; ";
                first5 += errs[(size_t)k];
            }
            cfgFail("N-02 优化后 LIR 自检失败: " + first5);
        };
        if (stage == "inline") {
            P("inline_v2", [&] { inlineCallsV2(prog.get()); });
        } else if (stage == "promote") {
            P("inline_v2", [&] { inlineCallsV2(prog.get()); });
            P("promote", [&] { promoteGlobals(prog.get()); });
        } else if (stage == "f64") {
            P("inline_v2", [&] { inlineCallsV2(prog.get()); });
            P("promote", [&] { promoteGlobals(prog.get()); });
            P("infer_f64", [&] { inferF64(prog.get()); });
        } else if (stage == "peeph") {
            P("inline_v2", [&] { inlineCallsV2(prog.get()); });
            P("promote", [&] { promoteGlobals(prog.get()); });
            P("infer_f64", [&] { inferF64(prog.get()); });
            P("peephole", [&] { peepholeStage(prog.get()); });
        } else if (stage == "unbox") {
            // 与 index._aot_compile 的管线同序（缺末尾 coalesce_f：保留此档
            // 作 P3c 闸门；完整管线见 passes/ssa）。
            P("inline_v2", [&] { inlineCallsV2(prog.get()); });
            P("promote", [&] { promoteGlobals(prog.get()); });
            P("snapshot", [&] { snapshotUserFuncs(prog.get()); });
            P("infer_f64", [&] { inferF64(prog.get()); });
            P("peephole", [&] { peepholeStage(prog.get()); });
            P("unbox", [&] { unboxLoops(prog.get()); });
        } else if (stage == "passes" || stage == "ssa") {
            // 生产管线全链（index._aot_compile）：inline → promote → snapshot
            // → infer → optimize_f64（= peephole + unbox + coalesce_f + 自检）
            // → [ssa] ssa_regalloc → arena_loops。
            P("inline_v2", [&] { inlineCallsV2(prog.get()); });
            P("promote", [&] { promoteGlobals(prog.get()); });
            P("snapshot", [&] { snapshotUserFuncs(prog.get()); });
            P("infer_f64", [&] { inferF64(prog.get()); });
            P("peephole", [&] { peepholeStage(prog.get()); });
            P("unbox", [&] { unboxLoops(prog.get()); });
            P("coalesce_f", [&] { coalesceF(prog.get()); });
            P("verify", [&] { selfCheckLir(); });
            if (stage == "ssa") {
                P("ssa", [&] { ssaRegalloc(prog.get()); });
                P("arena", [&] { arenaLoops(prog.get()); });
            }
        } else if (stage == "auto") {
            // 【S4-PERF】`qotc run` 的默认档：生产全链优化 + 递归函数回滚。
            //
            // 依据（testing/perf/s4，同机同源实测）：F64 拆分与 SSA 槽合并
            // 对**递归**函数是净损失 —— 每层调用都要多跑几条 LOAD_F64 /
            // STORE_F64 与块间跳转，而递归函数本来就不可能靠内联消掉调用；
            // 反过来，非递归的直线循环与小函数收益极大（loop 150 万、call
            // 20 万档都是数量级差异）。
            //
            // 因此回滚粒度取**函数**而不是程序：先按生产链全量优化（内联已
            // 把非递归被调体搬进调用方，这部分收益保留），再把「处在调用环
            // 上」的函数整体还原到「内联 + 全局提升」形态。同一程序里递归
            // 部分不退化、非递归部分照拿收益。
            //
            // 注意：`--stage=passes|ssa` 两个档位的产物一字未改（回滚只发生
            // 在这个新档位里），`--emit=*` 的既有阶段因此逐字节不变。
            P("inline_v2", [&] { inlineCallsV2(prog.get()); });
            P("promote", [&] { promoteGlobals(prog.get()); });
            std::vector<LirFunction> base;
            for (const LirFunction* f : prog->allFuncs()) base.push_back(*f);
            P("infer_f64", [&] { inferF64(prog.get()); });
            P("peephole", [&] { peepholeStage(prog.get()); });
            P("unbox", [&] { unboxLoops(prog.get()); });
            P("coalesce_f", [&] { coalesceF(prog.get()); });
            P("ssa", [&] { ssaRegalloc(prog.get()); });
            P("arena", [&] { arenaLoops(prog.get()); });
            P("reroll", [&] {
                const std::vector<uint8_t> rec = recursiveFuncs(*prog);
                std::vector<LirFunction*> cur = prog->allFuncsMut();
                const size_t m = std::min(cur.size(), base.size());
                for (size_t k = 0; k < m; k++) {
                    if (rec[k]) *cur[k] = base[k];
                }
            });
            P("verify", [&] { selfCheckLir(); });
        } else if (stage == "v2") {
            std::string payload;
            for (const LirFunction* f : prog->allFuncs()) {
                Func2 f2 = fromV1(*f);
                payload += f2.dump();
                payload.push_back('\n');
            }
            std::FILE* f = out.empty() ? stdout : std::fopen(out.c_str(), "wb");
            if (!f) {
                std::fprintf(stderr, "无法写入输出文件: %s\n", out.c_str());
                return 1;
            }
            std::fwrite(payload.data(), 1, payload.size(), f);
            if (f != stdout) std::fclose(f);
            return 0;
        } else if (stage == "v2rt") {
            // 自检：v1 → v2 → v1 往返必须复现同一指令流（lir2 的布局/边显式化）。
            for (LirFunction* f : prog->allFuncsMut()) {
                Func2 f2 = fromV1(*f);
                toV1(f2, f);
            }
        } else if (stage != "lower") {
            std::fprintf(stderr, "暂不支持 --stage=%s\n", stage.c_str());
            return 1;
        }
       
        if (outProg != nullptr) *outProg = prog;
        if (noOut) return 0;  // 性能计时入口：管线跑完即返，不落产物
        const auto tDump = std::chrono::steady_clock::now();
        std::string payload;
        if (binary) {
            payload = prog->serialize();
        } else {
            payload = prog->dump();
            payload.push_back('\n');
        }
        dbgPhase("dump", tDump);
        std::FILE* f = out.empty() ? stdout : std::fopen(out.c_str(), "wb");
        if (!f) {
            std::fprintf(stderr, "无法写入输出文件: %s\n", out.c_str());
            return 1;
        }
        std::fwrite(payload.data(), 1, payload.size(), f);
        if (f != stdout) std::fclose(f);
        return 0;
    } catch (const CompileError& e) {
        std::fprintf(stderr, "%s\n", e.diag.format(color).c_str());
        return 2;
    }
}

// --emit=cpp / --emit=cppsplit：生产管线全链（index._aot_compile）→ C 源。
// 管线顺序与 Python 逐项对齐：inline → promote → snapshot → infer_f64 →
// optimize_f64（peephole + unbox + coalesce_f + 自检）→ ssa → arena。
int emitCpp(const std::string& in, const std::string& out, bool opt, bool inlineMode,
            bool color, bool split, bool dllExports, const std::string& srcName,
            const std::string& moduleMapPath, bool safeMode = false) {
    const CgenOptions copt{safeMode};
    auto tPhase = std::chrono::steady_clock::now();
    // 产物里记录的源路径（--srcname；缺省 = --in）。诊断/文件读取仍用 in。
    const std::string recPath = srcName.empty() ? in : srcName;
    // P6：模块归属表（split TU 按 require 模块分组——增量粒度的根基）。
    // 生产链 index.py 把 RequireInliner 的 module_of 落成 "函数名 模块名"
    // 行文件传进来；qotc 自身 --inline 模式则用内部 inliner 的模块表。
    std::map<std::string, std::string> moduleOf;
    if (split) {
        if (!moduleMapPath.empty()) {
            if (std::FILE* mf = std::fopen(moduleMapPath.c_str(), "rb")) {
                std::string line;
                int ch;
                while ((ch = std::fgetc(mf)) != EOF) {
                    if (ch == '\n') {
                        const size_t sp = line.find(' ');
                        if (sp != std::string::npos && sp > 0 &&
                            sp + 1 < line.size()) {
                            moduleOf[line.substr(0, sp)] = line.substr(sp + 1);
                        }
                        line.clear();
                    } else if (ch != '\r') {
                        line.push_back((char)ch);
                    }
                }
                if (!line.empty()) {
                    const size_t sp = line.find(' ');
                    if (sp != std::string::npos && sp > 0 &&
                        sp + 1 < line.size()) {
                        moduleOf[line.substr(0, sp)] = line.substr(sp + 1);
                    }
                }
                std::fclose(mf);
            }
        }
    }
    SourceFile src;
    Diag err;
    Inliner inliner;
    bool inlined = false;
    if (inlineMode) {
        std::string text;
        try {
            text = inliner.inlineFile(in);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
            return 1;
        }
        if (!SourceFile::fromText(text, recPath, &src, &err)) {
            std::fprintf(stderr, "%s\n", err.format(color).c_str());
            return 1;
        }
        inlined = true;
        // split 且无侧车：用内联器自己的模块表（与 Python module_of 同口径）。
        if (split && inlined && moduleOf.empty()) {
            for (const auto& kv : inliner.moduleOf()) moduleOf.emplace(kv.first, kv.second);
        }
    } else {
        if (!src.load(in, &err)) {
            std::fprintf(stderr, "%s\n", err.format(color).c_str());
            return 1;
        }
    }
    dbgPhase("read", tPhase);
    Ast ast;
    Parser parser(src, &ast);
    try {
        tPhase = std::chrono::steady_clock::now();
        uint32_t root = parser.parseProgram();
        Sema sema(&ast, dirOf(in), in);
        if (!sema.analyze(root, /*moduleUnit=*/false)) {
            printSemaWarnings(sema.errors(), in, sema.fatal());
            if (sema.fatal()) return 1;
        }
        MacroExpander macro(&ast, in);
        root = macro.expand(root);
        ProtoBinder binder(&ast);
        root = binder.bind(root);
        bool nullRoot = false;
        if (opt) {
            const Slot r = optimizeAst(&ast, root);
            if (r.tag == Slot::Tag::Null) {
                nullRoot = true;
            } else if (r.tag == Slot::Tag::Node) {
                root = r.idx;
            }
        }
        dbgPhase("front", tPhase);
        std::shared_ptr<VmCode> code;
        tPhase = std::chrono::steady_clock::now();
        if (nullRoot) {
            code = std::make_shared<VmCode>();
            VmInstr push;
            push.op = VM_PUSH_CONST;
            push.kind = VmInstr::ArgKind::None;
            code->instructions.push_back(push);
            code->sourceFile = recPath;
        } else {
            BytecodeCompiler compiler(&ast);
            code = compiler.compileAst(root, recPath);
        }
        dbgPhase("bytecode", tPhase);
        tPhase = std::chrono::steady_clock::now();
        std::shared_ptr<LirProgram> prog = lowerProgram(code);
        dbgPhase("lower", tPhase);
        const auto P = [&](const char* nm, const std::function<void()>& fn) {
            const auto s = std::chrono::steady_clock::now();
            fn();
            dbgPhase(nm, s);
        };
        P("inline_v2", [&] { inlineCallsV2(prog.get()); });
        P("promote", [&] { promoteGlobals(prog.get()); });
        P("snapshot", [&] { snapshotUserFuncs(prog.get()); });
        P("infer_f64", [&] { inferF64(prog.get()); });
        P("peephole", [&] { peepholeStage(prog.get()); });
        P("unbox", [&] { unboxLoops(prog.get()); });
        P("coalesce_f", [&] { coalesceF(prog.get()); });
        P("verify", [&] {
            // Python optimize_f64 收尾自检（失败即抛，两侧一致不产产物）。
            const std::vector<std::string> errs = prog->verify();
            if (!errs.empty()) {
                std::string first5;
                const int m = (int)std::min<size_t>(5, errs.size());
                for (int k = 0; k < m; k++) {
                    if (k) first5 += "; ";
                    first5 += errs[(size_t)k];
                }
                cfgFail("N-02 优化后 LIR 自检失败: " + first5);
            }
        });
        P("ssa", [&] { ssaRegalloc(prog.get()); });
        P("arena", [&] { arenaLoops(prog.get()); });
        // 【可鉴符】pass 会改槽号；用稳定的形参类型种子重算一次 typed 槽表。
        P("native_recompute", [&] { recomputeNativeTypes(prog.get()); });
        // 快照随行（N-04 快入口规划输入；快拍点=内联后/推断前）。
        const std::map<std::string, LirFunction>* snaps = &prog->fast_snapshots;
        tPhase = std::chrono::steady_clock::now();
        if (split) {
            const SplitBundle bundle =
                cgenGenerateSplit(*prog, recPath, snaps, &moduleOf, copt);
            dbgPhase("cgen", tPhase);
            const std::filesystem::path dir(out);
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            const auto writeText = [&](const std::string& name, const std::string& text) {
                std::FILE* f = std::fopen((dir / name).string().c_str(), "wb");
                if (!f) return false;
                std::fwrite(text.data(), 1, text.size(), f);
                std::fclose(f);
                return true;
            };
            if (!bundle.header.empty() && !writeText("qot_parts.h", bundle.header)) {
                std::fprintf(stderr, "无法写入 %s\n", (dir / "qot_parts.h").string().c_str());
                return 1;
            }
            if (!writeText("main_gen.cpp", bundle.main)) {
                std::fprintf(stderr, "无法写入主 TU\n");
                return 1;
            }
            for (const auto& kv : bundle.tus) {
                if (!writeText(kv.first + "_gen.cpp", kv.second)) {
                    std::fprintf(stderr, "无法写入 TU %s\n", kv.first.c_str());
                    return 1;
                }
            }
            return 0;
        }
        const std::string text = cgenGenerate(*prog, recPath, snaps, dllExports, copt);
        dbgPhase("cgen", tPhase);
        std::FILE* f = out.empty() ? stdout : std::fopen(out.c_str(), "wb");
        if (!f) {
            std::fprintf(stderr, "无法写入输出文件: %s\n", out.c_str());
            return 1;
        }
        std::fwrite(text.data(), 1, text.size(), f);
        if (f != stdout) std::fclose(f);
        return 0;
    } catch (const CompileError& e) {
        std::fprintf(stderr, "%s\n", e.diag.format(color).c_str());
        return 2;
    } catch (const CgenError& e) {
        std::fprintf(stderr, "AOT 编译失败: %s\n", e.what());
        return 1;
    }
}

// --emit=asm：生产管线全链（index._aot_compile）→ x64 GAS 汇编文本
// （lir_native.generate_asm 的 C++ 形态，逐字节对拍）。
// guiOut != nullptr：内嵌调用（--emit=exe），GUI 标记经出参返回、不写 stderr。
int emitAsm(const std::string& in, const std::string& out, bool opt,
            bool inlineMode, bool color, const std::string& srcName,
            bool* guiOut = nullptr) {
    auto tPhase = std::chrono::steady_clock::now();
    const std::string recPath = srcName.empty() ? in : srcName;
    SourceFile src;
    Diag err;
    if (inlineMode) {
        Inliner inliner;
        std::string text;
        try {
            text = inliner.inlineFile(in);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
            return 1;
        }
        if (!SourceFile::fromText(text, recPath, &src, &err)) {
            std::fprintf(stderr, "%s\n", err.format(color).c_str());
            return 1;
        }
    } else {
        if (!src.load(in, &err)) {
            std::fprintf(stderr, "%s\n", err.format(color).c_str());
            return 1;
        }
    }
    dbgPhase("read", tPhase);
    Ast ast;
    Parser parser(src, &ast);
    try {
        tPhase = std::chrono::steady_clock::now();
        uint32_t root = parser.parseProgram();
        Sema sema(&ast, dirOf(in), in);
        if (!sema.analyze(root, /*moduleUnit=*/false)) {
            printSemaWarnings(sema.errors(), in, sema.fatal());
            if (sema.fatal()) return 1;
        }
        MacroExpander macro(&ast, in);
        root = macro.expand(root);
        ProtoBinder binder(&ast);
        root = binder.bind(root);
        bool nullRoot = false;
        if (opt) {
            const Slot r = optimizeAst(&ast, root);
            if (r.tag == Slot::Tag::Null) {
                nullRoot = true;
            } else if (r.tag == Slot::Tag::Node) {
                root = r.idx;
            }
        }
        dbgPhase("front", tPhase);
        std::shared_ptr<VmCode> code;
        tPhase = std::chrono::steady_clock::now();
        if (nullRoot) {
            code = std::make_shared<VmCode>();
            VmInstr push;
            push.op = VM_PUSH_CONST;
            push.kind = VmInstr::ArgKind::None;
            code->instructions.push_back(push);
            code->sourceFile = recPath;
        } else {
            BytecodeCompiler compiler(&ast);
            code = compiler.compileAst(root, recPath);
        }
        dbgPhase("bytecode", tPhase);
        tPhase = std::chrono::steady_clock::now();
        std::shared_ptr<LirProgram> prog = lowerProgram(code);
        dbgPhase("lower", tPhase);
        const auto P = [&](const char* nm, const std::function<void()>& fn) {
            const auto s = std::chrono::steady_clock::now();
            fn();
            dbgPhase(nm, s);
        };
        P("inline_v2", [&] { inlineCallsV2(prog.get()); });
        P("promote", [&] { promoteGlobals(prog.get()); });
        P("snapshot", [&] { snapshotUserFuncs(prog.get()); });
        P("infer_f64", [&] { inferF64(prog.get()); });
        P("peephole", [&] { peepholeStage(prog.get()); });
        P("unbox", [&] { unboxLoops(prog.get()); });
        P("coalesce_f", [&] { coalesceF(prog.get()); });
        P("verify", [&] {
            // Python optimize_f64 收尾自检（失败即抛，两侧一致不产产物）。
            const std::vector<std::string> errs = prog->verify();
            if (!errs.empty()) {
                std::string first5;
                const int m = (int)std::min<size_t>(5, errs.size());
                for (int k = 0; k < m; k++) {
                    if (k) first5 += "; ";
                    first5 += errs[(size_t)k];
                }
                cfgFail("N-02 优化后 LIR 自检失败: " + first5);
            }
        });
        P("ssa", [&] { ssaRegalloc(prog.get()); });
        P("arena", [&] { arenaLoops(prog.get()); });
        // 【可鉴符】pass 会改槽号；用稳定的形参类型种子重算一次 typed 槽表。
        P("native_recompute", [&] { recomputeNativeTypes(prog.get()); });
        // 快照随行（N-04 快入口规划输入；快拍点=内联后/推断前）。
        const std::map<std::string, LirFunction>* snaps = &prog->fast_snapshots;
        tPhase = std::chrono::steady_clock::now();
        const std::string text = nativeGenerateAsm(*prog, snaps);
        dbgPhase("native", tPhase);
        // P6 生产切换：GUI 标记（index.py 从这里取 gui_objects 链接口径；
        // 口径与 Python name_table 扫描同源，见 NativeCg::usesGui）。
        const bool _gui = qotc::nativeUsesGui(*prog, snaps);
        if (guiOut != nullptr) {
            *guiOut = _gui;
        } else {
            std::fprintf(stderr, "[qotc-gui] %d\n", _gui ? 1 : 0);
        }
        std::FILE* f = out.empty() ? stdout : std::fopen(out.c_str(), "wb");
        if (!f) {
            std::fprintf(stderr, "无法写入输出文件: %s\n", out.c_str());
            return 1;
        }
        std::fwrite(text.data(), 1, text.size(), f);
        if (f != stdout) std::fclose(f);
        return 0;
    } catch (const CompileError& e) {
        std::fprintf(stderr, "%s\n", e.diag.format(color).c_str());
        return 2;
    } catch (const CgenError& e) {
        std::fprintf(stderr, "AOT 编译失败: %s\n", e.what());
        return 1;
    } catch (const NativeError& e) {
        std::fprintf(stderr, "native 编译失败: %s\n", e.what());
        return 1;
    }
}



bool exeEnvOn(const char* name) {
    const char* v = std::getenv(name);
    if (v == nullptr) return false;
    std::string s(v);
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return s == "1" || s == "true" || s == "yes" || s == "on";
}

std::string exeEnvStr(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

// 静态链接默认值：Windows 默认静态（PE 独立分发），POSIX 默认动态
// （ELF 静态不支持 dlopen —— FFI/插件会解析不到符号）。
bool exeStaticDefault() {
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

std::string exeSelfDir() {
#ifdef _WIN32
    char buf[4096];
    const DWORD n = GetModuleFileNameA(nullptr, buf, (DWORD)sizeof(buf));
    if (n == 0 || n >= sizeof(buf)) return std::string(".");
    std::filesystem::path p(buf);
    return p.parent_path().string();
#else
    // <qotc>/runtime 与仓库兜底都要先知道自己在哪：POSIX 用 /proc/self/exe
    // （readlink 给出符号链接解析后的真实路径）。
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return std::string(".");
    buf[n] = '\0';
    std::error_code ec;
    std::filesystem::path p = std::filesystem::absolute(buf, ec);
    return p.parent_path().string();
#endif
}

bool exeFileExists(const std::string& p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}

// 目录下 prefix*suffix 的最新文件（qotrt_<hash>.lib 的仓库兜底）。
std::string exeNewestFile(const std::string& dir, const std::string& prefix,
                          const std::string& suffix) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return std::string();
    std::string best;
    std::filesystem::file_time_type bestT{};
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end;
         it.increment(ec)) {
        const std::string nm = it->path().filename().string();
        if (nm.size() < prefix.size() + suffix.size()) continue;
        if (nm.compare(0, prefix.size(), prefix) != 0) continue;
        if (nm.compare(nm.size() - suffix.size(), suffix.size(), suffix) != 0) {
            continue;
        }
        std::error_code e2;
        const auto t = std::filesystem::last_write_time(it->path(), e2);
        if (e2) continue;
        if (best.empty() || t > bestT) {
            best = it->path().string();
            bestT = t;
        }
    }
    return best;
}

// 与 qot_cache 的 GUI 目标/库清单保持同步（三处之一：wingui/build.bat、
// build_qotgui.py、qot_cache.GUI_LIBS）。
const char* const kExeGuiLibs[] = {
    "-ld2d1",  "-ldwrite", "-lole32",  "-luuid",     "-lcomctl32",
    "-limm32", "-lgdi32",  "-luser32", "-ld3d11",    "-ldxgi",
    "-ldwmapi", "-lwindowscodecs",     "-lshell32"};
const char* const kExeGuiObjNames[] = {"qotgui_abi", "modern_window",
                                       "renderer", "qotrt_gui"};

struct ExeRtPaths {
    std::string header;
    // P0: extern-only 声明头（C++ AOT 后端 include 这个，不编运行时函数体）。
    std::string declHeader;
    // TLS 后端头（qot_tls.h）：runtime 头在 #include 它，必须一起拷到 TU 同目录。
    // native 形态不需要（TLS 实现已在 qotrt.lib 里）。
    std::string tlsHeader;
    std::string lib;
    // P0: C++ 链接变体运行时库（C++ AOT 后端链接这个；native 仍用 lib）。
    std::string cppLib;
    std::vector<std::string> guiObjs;
};

// 头文件随 TU 落盘：用「读 + 写」而不是 fs::copy_file（MinGW 的 copy_file 在
// 目标已存在时即使给 overwrite_existing 也会报 EEXIST，实测）。
bool exeCopyBlobRetry(const std::string& src, const std::string& dst) {
    std::string blob;
    if (std::FILE* rf = std::fopen(src.c_str(), "rb")) {
        char buf[1 << 16];
        size_t n = 0;
        while ((n = std::fread(buf, 1, sizeof(buf), rf)) > 0) blob.append(buf, n);
        std::fclose(rf);
    }
    if (blob.empty()) return false;
    for (int attempt = 0; attempt < 4; attempt++) {
        std::FILE* wf = std::fopen(dst.c_str(), "wb");
        if (wf) {
            const bool wrote = std::fwrite(blob.data(), 1, blob.size(), wf) == blob.size();
            std::fclose(wf);
            if (wrote) return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
    }
    return false;
}

// 运行时静态库文件名（跟随平台 ABI 形态）。
const char* exeRtLibName()
{
#ifdef _WIN32
    return "qotrt.lib";
#else
    return "libqotrt.a";
#endif
}

// 运行时资源定位：--rt-dir → <qotc>/runtime → 仓库开发树兜底。
ExeRtPaths exeResolveRt(const std::string& rtDirOpt, bool needLib) {
    ExeRtPaths rt;
    const std::string exeD = exeSelfDir();
    const std::string libName = exeRtLibName();
    std::vector<std::string> dirs;
    if (!rtDirOpt.empty()) dirs.push_back(rtDirOpt);
    dirs.push_back(exeD + "/runtime");
    for (const auto& d : dirs) {
        if (rt.header.empty() && exeFileExists(d + "/qot_aot_runtime.h")) {
            rt.header = d + "/qot_aot_runtime.h";
        }
        if (rt.declHeader.empty() && exeFileExists(d + "/qot_aot_runtime_decl.h")) {
            rt.declHeader = d + "/qot_aot_runtime_decl.h";
        }
        if (rt.cppLib.empty() && exeFileExists(d + "/libqotrt_cpp.a")) {
            rt.cppLib = d + "/libqotrt_cpp.a";
        }
        if (rt.tlsHeader.empty() && exeFileExists(d + "/qot_tls.h")) {
            rt.tlsHeader = d + "/qot_tls.h";
        }
        if (rt.lib.empty() && needLib && exeFileExists(d + "/" + libName)) {
            rt.lib = d + "/" + libName;
        }
        if (rt.guiObjs.empty()) {
            std::vector<std::string> objs;
            bool ok = true;
            for (const char* nm : kExeGuiObjNames) {
                const std::string p = d + "/gui_" + nm + ".o";
                if (!exeFileExists(p)) {
                    ok = false;
                    break;
                }
                objs.push_back(p);
            }
            if (ok) rt.guiObjs = objs;
        }
    }
    // 仓库开发树兜底（分布形态不需要）。
    const std::string root = exeD + "/..";
    if (rt.header.empty()) {
        const std::string h = root + "/ot-asset/c/aot/qot_aot_runtime.h";
        if (exeFileExists(h)) rt.header = h;
    }
    if (rt.declHeader.empty()) {
        const std::string h = exeD + "/runtime/qot_aot_runtime_decl.h";
        if (exeFileExists(h)) rt.declHeader = h;
    }
    if (rt.cppLib.empty()) {
        const std::string p = exeD + "/runtime/libqotrt_cpp.a";
        if (exeFileExists(p)) rt.cppLib = p;
    }
    if (rt.tlsHeader.empty()) {
        const std::string h = root + "/ot-asset/c/aot/qot_tls.h";
        if (exeFileExists(h)) rt.tlsHeader = h;
    }
    if (needLib && rt.lib.empty()) {
#ifdef _WIN32
        rt.lib = exeNewestFile(root + "/build", "qotrt_", ".lib");
#else
        // POSIX：仓库兜底也认 qotc/runtime/libqotrt.a（build.sh 打包位置）。
        const std::string rl = exeD + "/runtime/libqotrt.a";
        if (exeFileExists(rl)) rt.lib = rl;
#endif
    }
    if (rt.guiObjs.empty()) {
        std::vector<std::string> objs;
        bool ok = true;
        for (const char* nm : kExeGuiObjNames) {
            const std::string p = root + "/build/gui_" + std::string(nm) + ".o";
            if (!exeFileExists(p)) {
                ok = false;
                break;
            }
            objs.push_back(p);
        }
        if (ok) rt.guiObjs = objs;
    }
    return rt;
}

// 子进程（继承 stdio：g++ 诊断直通 stderr）；返回退出码。
int exeSpawnWait(const std::vector<std::string>& argv, const std::string& cwd) {
    if (argv.empty()) return 127;
#ifdef _WIN32
    char oldcwd[4096];
    const bool haveOld = _getcwd(oldcwd, (int)sizeof(oldcwd)) != nullptr;
    if (!cwd.empty()) _chdir(cwd.c_str());
    std::vector<const char*> args;
    args.reserve(argv.size() + 1);
    for (const auto& a : argv) args.push_back(a.c_str());
    args.push_back(nullptr);
    const intptr_t rc = _spawnvp(_P_WAIT, args[0], args.data());
    if (!cwd.empty() && haveOld) _chdir(oldcwd);
    return rc < 0 ? 127 : (int)rc;
#else
    std::string cmd;
    for (const auto& a : argv) {
        if (!cmd.empty()) cmd.push_back(' ');
        cmd.push_back('"');
        cmd += a;
        cmd.push_back('"');
    }
    if (!cwd.empty()) cmd = "cd \"" + cwd + "\" && " + cmd;
    return std::system(cmd.c_str());
#endif
}

bool exeFileContains(const std::string& path, const std::string& needle) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::string all;
    char buf[1 << 16];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) all.append(buf, n);
    std::fclose(f);
    return all.find(needle) != std::string::npos;
}

// 源里是否出现 require 语句（词边界 + 后随空白/引号）。生产链（index.py）
// 对 require 工程隐式内联；--emit=exe 独立使用时按同一语义自动开 --inline。
bool exeSourceMentionsRequire(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::string all;
    char buf[1 << 16];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) all.append(buf, n);
    std::fclose(f);
    size_t pos = 0;
    while ((pos = all.find("require", pos)) != std::string::npos) {
        const bool leftOk = (pos == 0) ||
                            !(std::isalnum((unsigned char)all[pos - 1]) ||
                              all[pos - 1] == '_');
        size_t k = pos + 7;
        while (k < all.size() && (all[k] == ' ' || all[k] == '\t')) k++;
        const bool rightOk = k < all.size() && all[k] == '"';
        if (leftOk && rightOk) return true;
        pos += 7;
    }
    return false;
}

// ---- 独立编排（qotc build）的 CAS：exe 层内容寻址 ----
// 目录：<QOT_CACHE_DIR 或 ~/.qot/cache>/qotc/v1/exe/<key>.exe
// key 组件与 qot_cache.toolchain_key 同语义（semver/form/csrc/rt/flags/compiler），
// 但**不复用** Python 的 key（命名空间 qotc/v1 隔离，互不可见）。
std::string exeCacheRoot() {
    std::string root = exeEnvStr("QOT_CACHE_DIR");
    if (root.empty()) {
        const std::string home = exeEnvStr("USERPROFILE").empty() ? exeEnvStr("HOME")
                                                                 : exeEnvStr("USERPROFILE");
        root = home + "/.qot/cache";
    }
    return root + "/qotc/v1/exe";
}

// g++ 身份（路径 + 大小 + mtime）：编译器升级必须让 key 变化。
std::string exeCompilerId(const std::string& gxx) {
    std::string id = gxx;
    std::error_code ec;
    const std::string p = std::filesystem::exists(gxx, ec)
                              ? gxx
                              : (gxx == "g++" ? std::string() : std::string());
    std::string probe = p;
    if (probe.empty()) {
        // 解析 PATH 里的 g++（只用于取身份，不参与命令行）
        const char* pathEnv = std::getenv("PATH");
        if (pathEnv) {
            std::string all(pathEnv);
            size_t pos = 0;
            while (pos <= all.size()) {
                const size_t semi = all.find(';', pos);
                const std::string dir = all.substr(
                    pos, semi == std::string::npos ? std::string::npos : semi - pos);
                if (!dir.empty()) {
                    const std::string cand = dir + "/g++.exe";
                    if (exeFileExists(cand)) {
                        probe = cand;
                        break;
                    }
                }
                if (semi == std::string::npos) break;
                pos = semi + 1;
            }
        }
    }
    if (!probe.empty()) {
        std::error_code e2;
        const auto sz = std::filesystem::file_size(probe, e2);
        if (!e2) id += "|" + std::to_string((unsigned long long)sz);
        const auto tm = std::filesystem::last_write_time(probe, e2);
        if (!e2) id += "|" + std::to_string((long long)tm.time_since_epoch().count());
    }
    return id;
}

bool exeCopyTo(const std::string& from, const std::string& to) {
    std::error_code ec;
    if (!to.empty()) std::filesystem::create_directories(
        std::filesystem::path(to).parent_path(), ec);
    std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing,
                               ec);
    return !ec;
}

int emitExe(const std::string& in, const std::string& out, bool opt,
            bool inlineMode, bool color, bool nativeBackend,
            const std::string& srcName, const std::string& moduleMapPath,
            int guiMode, const std::string& rtDirOpt,
            bool useCache = false, bool verbose = false, bool force = false,
            const std::string& cKeepPath = std::string(), bool safeMode = false) {
    if (out.empty()) {
        std::fprintf(stderr, "--emit=exe 需要 --out=<输出 .exe>\n");
        return 1;
    }
/* SysV 形态已落地（native.cpp ABI 抽象 + qotc/runtime/libqotrt.a）：
   POSIX 下 --native 走 SysV x64 汇编 + GNU as/ld，与 Windows 的
   Win64 COFF + qotrt.lib 同源代码双 target。不再是 Windows-only。 */
    if (!inlineMode && exeSourceMentionsRequire(in)) inlineMode = true;
    std::error_code ec;
    std::filesystem::path outAbs = std::filesystem::absolute(out, ec);
    if (ec) outAbs = out;
    if (!outAbs.parent_path().empty()) {
        std::filesystem::create_directories(outAbs.parent_path(), ec);
    }
    const std::string tag = std::to_string(
        (long long)std::chrono::high_resolution_clock::now()
            .time_since_epoch()
            .count());
#ifdef _WIN32
    const std::string pidTag = std::to_string((long long)_getpid());
#else
    const std::string pidTag = std::to_string((long long)getpid());
#endif
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path(ec) / ("qotc_exe_" + pidTag + "_" + tag);
    std::filesystem::create_directories(tmp, ec);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code e;
            std::filesystem::remove_all(p, e);
        }
    } cleanup{tmp};

    const std::string gxx =
        exeEnvStr("QOT_CXX").empty() ? std::string("g++") : exeEnvStr("QOT_CXX");
    // ---- 1) 产物文本 ----
    bool gui = false;
    std::string unitPath;
    if (nativeBackend) {
        unitPath = (tmp / "gen.s").string();
        const int rc = emitAsm(in, unitPath, opt, inlineMode, color, srcName, &gui);
        if (rc != 0) return rc;
    } else {
        // 单 TU 的 C 文本落在产物同目录（`<stem>_gen.cpp`，index.py 既有契约；
        // --emit-c=PATH 由调用方通过 cKeepPath 覆盖）。缓存 key 只吃内容。
        unitPath = cKeepPath.empty() ? (tmp / "gen.cpp").string() : cKeepPath;
        std::error_code ec3;
        if (!cKeepPath.empty()) {
            std::filesystem::create_directories(
                std::filesystem::path(cKeepPath).parent_path(), ec3);
        }
        const int rc = emitCpp(in, unitPath, opt, inlineMode, color,
                               /*split=*/false, /*dllExports=*/false, srcName,
                               moduleMapPath, safeMode);
        if (rc != 0) return rc;
        // Python qot_cache.uses_gui：生成的 C 里是否出现 qotrt_vg_。
        gui = exeFileContains(unitPath, "qotrt_vg_");
    }
    if (guiMode == 1) gui = true;
    if (guiMode == 2) gui = false;

    // ---- 2) 工具链 flags（与 qot_cache 同口径）----
    const bool dev = exeEnvOn("QOT_AOT_DEV");
    const bool fast = exeEnvOn("QOT_AOT_FAST");
    std::vector<std::string> optFlags;
    if (dev) {
        optFlags.push_back(exeEnvOn("QOT_AOT_DEV_INLINE") ? "-O1" : "-O0");
    } else if (fast) {
        // 开发迭代中间档：禁掉「只调用一次以外」的内联。
        // 实测大模块（http2/gzip）首次编译 72s → 21s，运行代价约 2.3x；
        // 比 QOT_AOT_DEV=1（-O0，14s 编译但约 6x 运行代价）更适合边写边跑。
        optFlags.push_back("-O2");
        optFlags.push_back("-fno-inline");
        optFlags.push_back("-finline-functions-called-once");
    } else {
        optFlags.push_back("-O2");
    }
    bool staticOn;
    if (dev) {
        staticOn = exeEnvOn("QOT_STATIC");
    } else {
        std::string v = exeEnvStr("QOT_STATIC");
        std::transform(v.begin(), v.end(), v.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        if (v.empty()) {
            // POSIX 默认**动态**：ELF 静态可执行文件不支持 dlopen（FFI/插件
            // 拿不到符号），与 qot_cache.static_link_enabled 同口径。
            staticOn = exeStaticDefault();
        } else {
            staticOn = !(v == "0" || v == "off" || v == "no" || v == "false");
        }
    }
    std::vector<std::string> staticFlags;
    if (staticOn) {
        staticFlags = {"-static", "-static-libgcc", "-static-libstdc++"};
    }
#ifdef _WIN32
    const std::vector<std::string> determinism = {"-Wl,--no-insert-timestamp"};
    // TLS 客户端：SChannel 走 secur32（SSPI）+ crypt32（证书链/策略）
    const std::vector<std::string> netlibs = {"-lws2_32", "-lsecur32", "-lcrypt32"};
#else
    const std::vector<std::string> determinism = {"-Wl,--build-id=none"};
    // libm：Ubuntu 的 --as-needed 会丢掉未被直接引用的 -lm，而运行时的
    // sqrt/pow/fmod 走 FFI 解析，必须显式带上（否则符号解析失败）。
    // -lssl -lcrypto：TLS 客户端走系统 OpenSSL（见 qot_tls.h）。
    const std::vector<std::string> netlibs = {"-lm", "-lssl", "-lcrypto"};
#endif

    // ---- 3) 资源 ----
    const ExeRtPaths rt = exeResolveRt(rtDirOpt, nativeBackend);
    if (!nativeBackend && rt.header.empty()) {
        std::fprintf(stderr,
                     "找不到 qot_aot_runtime.h（查过 --rt-dir / <qotc>/runtime / "
                     "仓库 ot-asset/c/aot）\n");
        return 1;
    }
    if (nativeBackend && rt.lib.empty()) {
        std::fprintf(stderr,
                     "找不到 qotrt.lib（--native 需要预编运行时；查过 --rt-dir / "
                     "<qotc>/runtime / 仓库 build/qotrt_*.lib）\n");
        return 1;
    }
    if (gui && rt.guiObjs.empty()) {
#ifdef _WIN32
        std::fprintf(stderr,
                     "GUI 程序需要 wingui 目标文件（gui_*.o）：查过 --rt-dir / "
                     "<qotc>/runtime / 仓库 build/\n");
#else
        // wingui 后端 = Direct2D/DirectWrite，POSIX 侧没有对应实现（不是缺文件）。
        std::fprintf(stderr,
                     "GUI 程序需要 wingui 后端（Direct2D/DirectWrite），POSIX 无该形态："
                     "本程序里出现了 qotrt_vg_* 调用。\n");
#endif
        return 1;
    }

    const std::string cwd = outAbs.parent_path().empty()
                                ? std::string(".")
                                : outAbs.parent_path().string();

    // ---- 3.5) 独立编排的 exe 级 CAS（qotc build）----
    // key 只用**语义**组件：生成文本内容、runtime 内容、语义 flags、编译器身份、
    // 后端/GUI/dev 形态。路径/时间戳一律不进 key（否则 warm 永不命中）。
    std::string cachePath;
    std::string cacheKey;
    if (useCache) {
        const std::string hSrc = sha256File(unitPath);
        const std::string hRt =
            nativeBackend ? sha256File(rt.lib) : sha256File(rt.header);
        std::string sem;
        sem += "qotc-build-v1\n";
        sem += std::string("semver:qot-ci/2\n");
        sem += std::string("form:") + (nativeBackend ? "native" : "cpp") + "\n";
        sem += std::string("gui:") + (gui ? "1" : "0") + "\n";
        sem += std::string("dev:") + (dev ? "1" : "0") + "\n";
        sem += std::string("mode:") + (safeMode ? "safe" : "naked") + "\n";
        sem += std::string("src:") + hSrc + "\n";
        sem += std::string("rt:") + hRt + "\n";
        if (!nativeBackend && !rt.tlsHeader.empty()) {
            sem += std::string("tls:") + sha256File(rt.tlsHeader) + "\n";
        }
        sem += std::string("cxx:") + exeCompilerId(gxx) + "\n";
        sem += "flags:";
        for (const auto& f : optFlags) sem += f + " ";
        for (const auto& f : staticFlags) sem += f + " ";
        sem += "-s ";
        for (const auto& f : determinism) sem += f + " ";
        for (const auto& f : netlibs) sem += f + " ";
        if (gui) {
            for (const auto& o : rt.guiObjs) sem += sha256File(o) + " ";
            for (const char* l : kExeGuiLibs) sem += std::string(l) + " ";
        }
        sem += "\n";
        cacheKey = sha256Hex(sem);
        cachePath = exeCacheRoot() + "/" + cacheKey + ".exe";
        if (!force && exeFileExists(cachePath)) {
            if (!exeCopyTo(cachePath, outAbs.string())) {
                std::fprintf(stderr, "缓存命中但拷贝失败: %s\n", cachePath.c_str());
                return 1;
            }
            if (verbose) {
                std::fprintf(stderr, "[qotc] exe cache HIT  %s\n", cacheKey.c_str());
            }
            return 0;
        }
        if (verbose) {
            std::fprintf(stderr, "[qotc] exe cache MISS %s\n", cacheKey.c_str());
        }
    }

    // ---- 4) 汇编 / 编译 ----
    std::string objPath;
    if (nativeBackend) {
        // g++ -c gen.s -o gen.o（与 lir_native.assemble_obj 同命令）。
        objPath = (tmp / "gen.o").string();
        std::vector<std::string> cmd = {gxx, "-c", unitPath, "-o", objPath};
        if (exeSpawnWait(cmd, tmp.string()) != 0 || !exeFileExists(objPath)) {
            std::fprintf(stderr, "native 汇编失败\n");
            return 1;
        }
    }

    // ---- 5) 链接 ----
    std::vector<std::string> cmd = {gxx};
    if (!nativeBackend) {
        cmd.push_back("-std=c++17");
        cmd.insert(cmd.end(), optFlags.begin(), optFlags.end());
        cmd.push_back("-finput-charset=utf-8");
    }
    cmd.insert(cmd.end(), staticFlags.begin(), staticFlags.end());
    cmd.push_back("-s");
    if (nativeBackend) {
        cmd.push_back(objPath);
        cmd.push_back(rt.lib);
    } else {
        // 冷编语义：runtime 头拷到 TU 同目录（quoted include 的解析点）。
        // TU 可能落在产物目录（`<stem>_gen.cpp`）—— 头必须跟着 TU 走，
        // 且**覆盖**旧副本（陈旧头会被 quoted include 优先命中，K4 禁止）。
        const std::string side =
            (std::filesystem::path(unitPath).parent_path() /
             std::filesystem::path(rt.header).filename()).string();
        std::error_code e2;
        if (!std::filesystem::path(side).parent_path().empty()) {
            std::filesystem::create_directories(
                std::filesystem::path(side).parent_path(), e2);
        }
        // 用「读 + 写」而不是 fs::copy_file：MinGW 的 copy_file 在目标已存在时
        // 即使给了 overwrite_existing 也会报 EEXIST（实测）；读写在 Windows 上
        // 还会自动绕过杀软短暂持有（配合同款重试）。
        if (!exeCopyBlobRetry(rt.header, side)) {
            std::fprintf(stderr, "runtime 头拷贝失败: %s\n", side.c_str());
            return 1;
        }
        // P0: 生成代码 #include 的是 extern-only 声明头，必须同目录落盘。
        if (!rt.declHeader.empty()) {
            const std::string dside =
                (std::filesystem::path(unitPath).parent_path() /
                 std::filesystem::path(rt.declHeader).filename()).string();
            if (!exeCopyBlobRetry(rt.declHeader, dside)) {
                std::fprintf(stderr, "runtime 声明头拷贝失败: %s\n", dside.c_str());
                return 1;
            }
        }
        // TLS 后端头（runtime 头 #include "qot_tls.h"）必须同目录落盘。
        // 缺失时不在这里判死：native 形态不需要它，C 形态由编译期报错指出。
        if (!rt.tlsHeader.empty()) {
            const std::string tlsSide =
                (std::filesystem::path(unitPath).parent_path() /
                 std::filesystem::path(rt.tlsHeader).filename()).string();
            if (!exeCopyBlobRetry(rt.tlsHeader, tlsSide)) {
                std::fprintf(stderr, "TLS 头拷贝失败: %s\n", tlsSide.c_str());
                return 1;
            }
        }
        cmd.push_back(unitPath);
        // P0: C++ 后端链接 extern 运行时库（函数体只在库里编译一次）。
        if (!rt.cppLib.empty()) cmd.push_back(rt.cppLib);
    }
    if (gui) {
        // 顺序契约：GUI 目标/库必须排在输入文件之后（GNU ld 按序解析符号）。
        for (const auto& o : rt.guiObjs) cmd.push_back(o);
        for (const char* l : kExeGuiLibs) cmd.push_back(l);
    }
    cmd.push_back("-o");
    cmd.push_back(outAbs.string());
    for (const auto& l : netlibs) cmd.push_back(l);
    for (const auto& f : determinism) cmd.push_back(f);
    if (exeSpawnWait(cmd, cwd) != 0 || !exeFileExists(outAbs.string())) {
        std::fprintf(stderr, "链接失败（%s）\n", outAbs.string().c_str());
        return 1;
    }
    if (useCache && !cachePath.empty()) {
        // 先写临时再 rename：并发构建不会留下半个 exe。
        const std::string tmpCache = cachePath + ".tmp";
        if (exeCopyTo(outAbs.string(), tmpCache)) {
            std::error_code ec2;
            std::filesystem::rename(tmpCache, cachePath, ec2);
            if (ec2) {
                std::filesystem::remove(tmpCache, ec2);
            } else if (verbose) {
                std::fprintf(stderr, "[qotc] exe cache STORE %s\n", cacheKey.c_str());
            }
        }
    }
    return 0;
}

int emitTokens(const SourceFile& src, const std::string& out, bool color) {
    std::FILE* f = out.empty() ? stdout : std::fopen(out.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "无法写入输出文件: %s\n", out.c_str());
        return 1;
    }
    int rc = 0;
    try {
        Lexer lx(src);
        for (;;) {
            const Token t = lx.next();
            const std::string line = std::string(tokName(t.type)) + "\t" +
                                     std::to_string(t.line) + "\t" +
                                     std::to_string(t.col) + "\t" + tokenValue(t) + "\n";
            std::fwrite(line.data(), 1, line.size(), f);
            if (t.type == Tok::Eof) break;
        }
    } catch (const CompileError& e) {
        const std::string line = "#ERROR\t" + std::to_string(e.diag.code) + "\t" +
                                 escapeForDump(e.diag.message) + "\n";
        std::fwrite(line.data(), 1, line.size(), f);
        // 同时按 Python 的契约把诊断打到 stderr（对拍只比 --out 文件）
        std::fprintf(stderr, "%s\n", e.diag.format(color).c_str());
        rc = 2;
    }
    if (f != stdout) std::fclose(f);
    return rc;
}

}  // namespace

// 【S4】给 interp_cli.cpp 用的非 static 前端入口（复用 emitLir 的唯一管线）。
int s4EmitLir(const std::string &in, const std::string &out, bool opt, bool inlineMode,
              bool color, const std::string &stage, bool binary, bool noOut,
              std::shared_ptr<LirProgram> *outProg) {
    return emitLir(in, out, opt, inlineMode, color, stage, binary, noOut, outProg);
}

// ================================================================ split TU / dll
// 独立编排的第二、三形态：切分 TU（对象 CAS + 并行编译 + 链接 CAS）与 DLL。
// flag 与 qot_cache 的 _obj_flags/_link_flags/_exe_cmd 逐项对齐
// （parity_build 的 --split/--dll 断言即漂移闸门）。

struct SplitBuildOpts {
    bool opt = false;
    bool inlineMode = false;
    bool color = true;
    bool verbose = false;
    bool force = false;
    bool useCache = true;
    bool keepC = false;
    bool safeMode = false;
    int jobs = 0;
    std::string srcName;
    std::string moduleMap;
    std::string rtDir;
    std::string emitC;
};

int buildSplit(const std::string& in, const std::string& out, const SplitBuildOpts& bo) {
    std::error_code ec;
    std::filesystem::path outAbs = std::filesystem::absolute(out, ec);
    if (ec) outAbs = out;
    const std::string buildDir = outAbs.parent_path().empty()
                                     ? std::string(".")
                                     : outAbs.parent_path().string();
    std::filesystem::create_directories(buildDir, ec);

    // 目录名必须含 PID：并发构建（ci_concurrency 三连发）在高频时钟同刻
    // 会撞名 → 一方 remove_all 掉另一方正在编译的 TU（实测 tu_m04.cpp 消失）。
    const std::string tag = std::to_string(
        (long long)std::chrono::high_resolution_clock::now().time_since_epoch().count());
#ifdef _WIN32
    const std::string pid = std::to_string((long long)_getpid());
#else
    const std::string pid = std::to_string((long long)getpid());
#endif
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path(ec) / ("qotc_split_" + pid + "_" + tag);
    std::filesystem::create_directories(tmp, ec);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code e;
            std::filesystem::remove_all(p, e);
        }
    } cleanup{tmp};

    // ---- 1) 切分文本（qot_parts.h + main_gen.cpp + <tu>_gen.cpp）----
    {
        const int rc = emitCpp(in, tmp.string(), bo.opt, bo.inlineMode, bo.color,
                               /*split=*/true, /*dllExports=*/false, bo.srcName,
                               bo.moduleMap, bo.safeMode);
        if (rc != 0) return rc;
    }
    const std::string headerPath = (tmp / "qot_parts.h").string();
    std::string headerText;
    {
        std::FILE* f = std::fopen(headerPath.c_str(), "rb");
        if (f) {
            char buf[1 << 16];
            size_t n = 0;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) headerText.append(buf, n);
            std::fclose(f);
        }
    }
    std::vector<std::string> tuNames;
    for (std::filesystem::directory_iterator it(tmp, ec), end; !ec && it != end;
         it.increment(ec)) {
        const std::string nm = it->path().filename().string();
        if (nm.size() > 8 && nm.compare(nm.size() - 8, 8, "_gen.cpp") == 0) {
            tuNames.push_back(nm.substr(0, nm.size() - 8));
        }
    }
    std::sort(tuNames.begin(), tuNames.end());
    if (tuNames.empty()) {
        std::fprintf(stderr, "切分编译失败：没有产出任何 TU\n");
        return 1;
    }

    // ---- 2) 资源与 flags ----
    const ExeRtPaths rt = exeResolveRt(bo.rtDir, /*needLib=*/false);
    if (rt.header.empty()) {
        std::fprintf(stderr, "找不到 qot_aot_runtime.h（--rt-dir / <qotc>/runtime / 仓库兜底）\n");
        return 1;
    }
    // 头拷到 TU 同目录（quoted include 解析点）+ 覆盖旧副本。
    {
        const std::string side = (tmp / std::filesystem::path(rt.header).filename()).string();
        std::filesystem::copy_file(rt.header, side,
                                   std::filesystem::copy_options::overwrite_existing, ec);
        // P0: 生成 TU include extern-only 声明头，必须同目录落盘。
        if (!rt.declHeader.empty()) {
            const std::string dside =
                (tmp / std::filesystem::path(rt.declHeader).filename()).string();
            std::filesystem::copy_file(rt.declHeader, dside,
                                       std::filesystem::copy_options::overwrite_existing, ec);
        }
        if (!rt.tlsHeader.empty()) {
            const std::string tlsSide =
                (tmp / std::filesystem::path(rt.tlsHeader).filename()).string();
            std::filesystem::copy_file(rt.tlsHeader, tlsSide,
                                       std::filesystem::copy_options::overwrite_existing, ec);
        }
    }
    const std::string gxx =
        exeEnvStr("QOT_CXX").empty() ? std::string("g++") : exeEnvStr("QOT_CXX");
    const bool dev = exeEnvOn("QOT_AOT_DEV");
    const bool fast = exeEnvOn("QOT_AOT_FAST");
    std::vector<std::string> objFlags = {"-std=c++17"};
    if (dev) {
        objFlags.push_back(exeEnvOn("QOT_AOT_DEV_INLINE") ? "-O1" : "-O0");
    } else if (fast) {
        // 与 emitExe 同档（见上）：split 的每个 TU 也用快速档。
        objFlags.push_back("-O2");
        objFlags.push_back("-fno-inline");
        objFlags.push_back("-finline-functions-called-once");
    } else {
        objFlags.push_back("-O2");
    }
    objFlags.push_back("-finput-charset=utf-8");
    objFlags.push_back("-DQOT_RT_SPLIT");
    // 编译 cwd = 工作目录 + 相对源名：GCC 会把命令行的源**路径**写进 .file
    // 指令（STT_FILE），绝对临时路径会让对象（进而 exe）逐运行变化 —— 非确定性。
    objFlags.push_back("-I.");

    bool staticOn;
    if (dev) {
        staticOn = exeEnvOn("QOT_STATIC");
    } else {
        std::string v = exeEnvStr("QOT_STATIC");
        std::transform(v.begin(), v.end(), v.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        if (v.empty()) {
            staticOn = exeStaticDefault();  // POSIX 默认动态（dlopen 前提）
        } else {
            staticOn = !(v == "0" || v == "off" || v == "no" || v == "false");
        }
    }
    std::vector<std::string> linkFlags;
    if (staticOn) linkFlags = {"-static", "-static-libgcc", "-static-libstdc++"};
    linkFlags.push_back("-s");
#ifdef _WIN32
    std::vector<std::string> netlibs = {"-lws2_32", "-lsecur32", "-lcrypt32"};
    linkFlags.push_back("-Wl,--no-insert-timestamp");
#else
    std::vector<std::string> netlibs = {"-lm", "-lssl", "-lcrypto"};
    linkFlags.push_back("-Wl,--build-id=none");
#endif

    const std::string hdrHash = sha256Hex(headerText);
    // qot_parts.h 只 #include 运行时头，头的内容必须单独进对象缓存键，
    // 否则改 qot_aot_runtime.h（语义）后 split 会命中陈旧对象。
    const std::string rtHdrHash = sha256File(rt.header);
    // P0: 生成的 TU 实际 include decl 头；它的内容也必须进缓存键。
    const std::string declHash = rt.declHeader.empty() ? std::string()
                                                       : sha256File(rt.declHeader);
    const std::string cppLibHash = rt.cppLib.empty() ? std::string()
                                                     : sha256File(rt.cppLib);
    const std::string tlsHash = rt.tlsHeader.empty() ? std::string() : sha256File(rt.tlsHeader);
    const std::string cxxId = exeCompilerId(gxx);
    const std::string objDir = exeCacheRoot() + "/../obj";
    std::filesystem::create_directories(objDir, ec);

    struct TuJob {
        std::string name;
        std::string text;
        std::string srcPath;   // 编译输入（tu_<name>.cpp，与 Python 同名）
        std::string objKey;
        std::string objPath;
        std::string tmpPath;
        bool needCompile = false;
    };
    std::vector<TuJob> jobs;
    for (const std::string& nm : tuNames) {
        TuJob j;
        j.name = nm;
        const std::string p = (tmp / (nm + "_gen.cpp")).string();
        std::FILE* f = std::fopen(p.c_str(), "rb");
        if (f) {
            char buf[1 << 16];
            size_t n = 0;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) j.text.append(buf, n);
            std::fclose(f);
        }
        // 编译输入改名 tu_<name>.cpp —— GCC 会把源文件名写进对象（STT_FILE），
        // 名字不同 → 对象不同 → 链接产物不同（逐字节对拍的硬约束）。
        j.srcPath = (tmp / ("tu_" + nm + ".cpp")).string();
        {
            std::FILE* w = std::fopen(j.srcPath.c_str(), "wb");
            if (!w) {
                std::fprintf(stderr, "无法写入 %s\n", j.srcPath.c_str());
                return 1;
            }
            std::fwrite(j.text.data(), 1, j.text.size(), w);
            std::fclose(w);
        }
        std::string sem = "qotc-obj-v1\n";
        sem += "flags:";
        for (const auto& x : objFlags) sem += x + " ";
        sem += "\ncxx:" + cxxId + "\nheader:" + hdrHash + "\nrthdr:" + rtHdrHash +
               "\ndecl:" + declHash + "\ncxxlib:" + cppLibHash +
               "\ntls:" + tlsHash + "\ntu:" + j.name + "\n";
        sem += "src:" + sha256Hex(j.text) + "\n";
        j.objKey = sha256Hex(sem);
        j.objPath = objDir + "/" + j.objKey + ".o";
        j.needCompile = bo.force || !exeFileExists(j.objPath);
        j.tmpPath = (tmp / ("tu_" + nm + ".o")).string();
        jobs.push_back(std::move(j));
    }

    // ---- 3) 并行编译未命中 ----
    int needCount = 0;
    for (const TuJob& j : jobs) {
        if (j.needCompile) needCount++;
    }
    if (needCount > 0) {
        int jobCount = bo.jobs;
        if (jobCount <= 0) {
            unsigned hw = std::thread::hardware_concurrency();
            jobCount = hw == 0 ? 2 : std::min(4, (int)hw);
        }
        jobCount = std::max(1, std::min(jobCount, needCount));
        std::atomic<size_t> next{0};
        std::atomic<int> failed{0};
        auto worker = [&]() {
            for (;;) {
                const size_t k = next.fetch_add(1);
                if (k >= jobs.size()) return;
                TuJob& j = jobs[k];
                if (!j.needCompile) continue;
                std::vector<std::string> cmd = {gxx};
                cmd.insert(cmd.end(), objFlags.begin(), objFlags.end());
                cmd.push_back("-c");
                cmd.push_back("tu_" + j.name + ".cpp");  // 相对名（见 objFlags 注释）
                cmd.push_back("-o");
                cmd.push_back("tu_" + j.name + ".o");
                if (exeSpawnWait(cmd, tmp.string()) != 0 || !exeFileExists(j.tmpPath)) {
                    failed.fetch_add(1);
                    continue;
                }
                const std::string tmpObj = j.objPath + ".tmp";
                if (exeCopyTo(j.tmpPath, tmpObj)) {
                    std::error_code e2;
                    std::filesystem::rename(tmpObj, j.objPath, e2);
                    if (e2) std::filesystem::remove(tmpObj, e2);
                }
            }
        };
        std::vector<std::thread> pool;
        for (int t = 0; t < jobCount; t++) pool.emplace_back(worker);
        for (auto& th : pool) th.join();
        if (failed.load() != 0) {
            std::fprintf(stderr, "切分编译失败（%d 个 TU）\n", failed.load());
            return 1;
        }
    }

    // ---- 4) keep-c / emit-c ----
    if (bo.keepC|| !bo.emitC.empty()) {
        if (!headerText.empty()) {
            exeCopyTo(headerPath, (std::filesystem::path(buildDir) / "qot_parts.h").string());
        }
        for (const TuJob& j : jobs) {
            exeCopyTo((tmp / (j.name + "_gen.cpp")).string(),
                      (std::filesystem::path(buildDir) / (j.name + "_gen.cpp")).string());
        }
    }
    if (!bo.emitC.empty()) {
        exeCopyTo(headerPath, bo.emitC);
    }

    // ---- 5) 链接（对象 hash 集合 → exe CAS）----
    std::vector<std::string> objPaths;
    for (const TuJob& j : jobs) objPaths.push_back(j.objPath);
    // 链接顺序 = TU 名序（tuNames 已排序）。**刻意不模仿** Python 的
    // `sorted(abspath(obj))`：那是按它自己的 cache key 排序，key 公式不同 →
    // 顺序必不同。split 产物的闸门口径因此是「行为一致 + 同输入字节稳定」，
    // 而不是与 Python 链逐字节（见 parity_build 的 split 用例）。
    std::string linkSem = "qotc-link-v2\nflags:";
    for (const auto& x : linkFlags) linkSem += x + " ";
    for (const auto& x : netlibs) linkSem += x + " ";
    linkSem += "\ncxx:" + cxxId + "\ncxxlib:" + cppLibHash + "\n";
    for (const std::string& o : objPaths) linkSem += sha256File(o) + " ";
    linkSem += "\n";
    const std::string linkKey = sha256Hex(linkSem);
    const std::string linkCache = exeCacheRoot() + "/" + linkKey + ".exe";
    if (bo.useCache && !bo.force && exeFileExists(linkCache)) {
        if (!exeCopyTo(linkCache, outAbs.string())) {
            std::fprintf(stderr, "缓存命中但拷贝失败: %s\n", linkCache.c_str());
            return 1;
        }
        if (bo.verbose) std::fprintf(stderr, "[qotc] link cache HIT  %s\n", linkKey.c_str());
        return 0;
    }
    std::vector<std::string> cmd = {gxx};
    cmd.insert(cmd.end(), linkFlags.begin(), linkFlags.end());
    cmd.insert(cmd.end(), objPaths.begin(), objPaths.end());
    // P0: C++ split TU 也链接 extern 运行时库。
    if (!rt.cppLib.empty()) cmd.push_back(rt.cppLib);
    cmd.push_back("-o");
    cmd.push_back(outAbs.string());
    for (const auto& x : netlibs) cmd.push_back(x);
    if (exeSpawnWait(cmd, buildDir) != 0 || !exeFileExists(outAbs.string())) {
        std::fprintf(stderr, "链接失败（%s）\n", outAbs.string().c_str());
        return 1;
    }
    if (bo.useCache) {
        const std::string tmpCache = linkCache + ".tmp";
        if (exeCopyTo(outAbs.string(), tmpCache)) {
            std::error_code e2;
            std::filesystem::rename(tmpCache, linkCache, e2);
            if (e2) std::filesystem::remove(tmpCache, e2);
            else if (bo.verbose) std::fprintf(stderr, "[qotc] link cache STORE %s\n", linkKey.c_str());
        }
    }
    if (bo.verbose) {
        std::fprintf(stderr, "[qotc] split: tus=%d compiled=%d\n", (int)jobs.size(), needCount);
    }
    return 0;
}

int buildDll(const std::string& in, const std::string& outDll, const SplitBuildOpts& bo) {
    std::error_code ec;
    std::filesystem::path outAbs = std::filesystem::absolute(outDll, ec);
    if (ec) outAbs = outDll;
    const std::string buildDir = outAbs.parent_path().empty()
                                     ? std::string(".")
                                     : outAbs.parent_path().string();
    std::filesystem::create_directories(buildDir, ec);
    const std::string stem = outAbs.stem().string();
    const std::string cPath =
        bo.emitC.empty() ? (std::filesystem::path(buildDir) / (stem + "_gen.cpp")).string()
                         : bo.emitC;
    const int rc = emitCpp(in, cPath, bo.opt, bo.inlineMode, bo.color, /*split=*/false,
                           /*dllExports=*/true, bo.srcName, bo.moduleMap, bo.safeMode);
    if (rc != 0) return rc;
    const ExeRtPaths rt = exeResolveRt(bo.rtDir, /*needLib=*/false);
    if (rt.header.empty()) {
        std::fprintf(stderr, "找不到 qot_aot_runtime.h（--rt-dir / <qotc>/runtime / 仓库兜底）\n");
        return 1;
    }
    const std::string gxx =
        exeEnvStr("QOT_CXX").empty() ? std::string("g++") : exeEnvStr("QOT_CXX");
    const std::string rtDir = std::filesystem::path(rt.header).parent_path().string();
    std::vector<std::string> cmd = {gxx, "-std=c++17"};
    if (exeEnvOn("QOT_AOT_FAST") && !exeEnvOn("QOT_AOT_DEV")) {
        // 与 emitExe / split 同档（见上）
        cmd.push_back("-O2");
        cmd.push_back("-fno-inline");
        cmd.push_back("-finline-functions-called-once");
    } else {
        cmd.push_back("-O2");
    }
    cmd.push_back("-finput-charset=utf-8");
    cmd.push_back("-shared");
    cmd.push_back("-static-libgcc");
    cmd.push_back("-static-libstdc++");
#ifdef _WIN32
    const std::vector<std::string> netlibs = {"-lws2_32", "-lsecur32", "-lcrypt32"};
#else
    // POSIX 的 .so 必须 -fPIC（默认非 PIC 会有 R_X86_64_32 重定位错误），
    // 运行时的 sqrt/pow/fmod 走 FFI，-lm 也要显式带上。
    const std::vector<std::string> netlibs = {"-lm", "-lssl", "-lcrypto"};
    cmd.push_back("-fPIC");
#endif
    cmd.push_back("-I" + rtDir);
    cmd.push_back(cPath);
    cmd.push_back("-o");
    cmd.push_back(outAbs.string());
    // 库必须排在源文件之后（GNU ld 按命令行顺序解析符号）
    for (const auto& l : netlibs) cmd.push_back(l);
    if (exeSpawnWait(cmd, buildDir) != 0 || !exeFileExists(outAbs.string())) {
        std::fprintf(stderr, "dll 链接失败（%s）\n", outAbs.string().c_str());
        return 1;
    }
    return 0;
}

// ================================================================ qotc build
// 独立编排：源 → exe（emitCpp/emitAsm + g++ + exe 级 CAS），零 Python 依赖。
// 与 `--emit=exe`（薄壳、无缓存）共用同一套 flag/资源解析，区别只在缓存。
int runBuild(int argc, char** argv) {
    std::string src;
    std::string out;
    std::string srcName;
    std::string rtDir;
    bool nativeBackend = false;
    bool dev = false;
    bool opt = false;
    bool noCache = false;
    bool force = false;
    bool verbose = false;
    bool inlineMode = false;
    bool color = true;
    bool split = false;
    bool dll = false;
    bool keepC = false;
    bool safeMode = false;
    bool mirNoOwnership = false;
    bool mirStats = false;
    int jobs = 0;
    int guiMode = 0;
    std::string emitC;
    std::string moduleMap;
    std::string keepAsm;
    for (int i = 2; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "-o" && i + 1 < argc) {
            out = argv[++i];
        } else if (a.rfind("-o", 0) == 0 && a.size() > 2) {
            out = a.substr(2);
        } else if (a == "--native") {
            nativeBackend = true;
        } else if (a == "--dev") {
            dev = true;
        } else if (a == "--opt") {
            opt = true;
        } else if (a == "--no-cache") {
            noCache = true;
        } else if (a == "--force") {
            force = true;
        } else if (a == "-v" || a == "--verbose") {
            verbose = true;
        } else if (a == "--inline") {
            inlineMode = true;
        } else if (a == "--safe") {
            safeMode = true;
        } else if (a == "--split") {
            split = true;
        } else if (a == "--dll") {
            dll = true;
        } else if (a == "-j" || a == "--jobs") {
            if (i + 1 < argc) {
                jobs = std::atoi(argv[++i]);
            }
        } else if (a.rfind("-j", 0) == 0 && a.size() > 2) {
            jobs = std::atoi(a.c_str() + 2);
        } else if (a.rfind("--emit-c=", 0) == 0) {
            emitC = a.substr(9);
        } else if (a == "--keep-c") {
            keepC = true;
        } else if (a.rfind("--module-map=", 0) == 0) {
            moduleMap = a.substr(13);
        } else if (a == "--explain" || a == "--stats") {
            verbose = true;
        } else if (a == "--no-color") {
            color = false;
        } else if (a == "--gui") {
            guiMode = 1;
        } else if (a == "--no-gui") {
            guiMode = 2;
        } else if (a.rfind("--rt-dir=", 0) == 0) {
            rtDir = a.substr(9);
        } else if (a.rfind("--srcname=", 0) == 0) {
            srcName = a.substr(10);
        } else if (a == "--no-ownership") {
            mirNoOwnership = true;
        } else if (a == "--ownership") {
            mirNoOwnership = false;
        } else if (a == "--mir-stats") {
            mirStats = true;
        } else if (a.rfind("--emit-asm=", 0) == 0) {
            keepAsm = a.substr(11);
        } else if (a == "-h" || a == "--help") {
            std::printf(
                "用法: qotc build <源.qot> [-o 输出.exe] [选项]\n"
                "  默认走 QOT-MIR → QBE（--no-ownership 关闭显式所有权指令）\n"
                "  --mir-stats     打印函数级编译/缓存/并发统计\n"
                "  --emit-asm=PATH 保留 QBE 生成的汇编\n"
                "  以下为旧 C++ 后端兼容选项（显式指定 --split/--dll/--native/--safe/--emit-c 时走冻结旧路径）：\n"
                "  --native        x64 后端（asm + qotrt.lib），缺省 C 后端\n"
                "  --dev           开发档（-O0，动态链接；QOT_AOT_DEV 同义）\n"
                "  --opt           AST 优化（等价 astcomopt）\n"
                "  --split         切分 TU（对象 CAS + 并行编译 -j N + 链接 CAS）\n"
                "  --dll           产 DLL（宿主导出桥；不做字节缓存）\n"
                "  -j N            切分编译并行度（缺省 min(4, CPU)）\n"
                "  --emit-c=PATH   把生成的 C 文本写到指定路径\n"
                "  --keep-c        保留 C 文本（单 TU 默认就保留；split 落到产物目录）\n"
                "  --no-cache      禁用 exe 级内容寻址缓存\n"
                "  --force         忽略缓存命中也重编\n"
                "  -v, --verbose   打印缓存命中/耗时\n"
                "  --rt-dir=DIR    运行时资源目录（qot_aot_runtime.h/qotrt.lib/gui_*.o）\n"
                "  --gui/--no-gui  强制/禁止 GUI 链接\n"
                "  --srcname=PATH  产物里记录的源路径（缺省用 <源.qot>）\n");
            return 0;
        } else if (!a.empty() && a[0] == '-') {
            std::fprintf(stderr, "qotc build: 未知选项 %s\n", a.c_str());
            return 1;
        } else if (src.empty()) {
            src = a;
        } else {
            std::fprintf(stderr, "qotc build: 多余的参数 %s\n", a.c_str());
            return 1;
        }
    }
    if (src.empty()) {
        std::fprintf(stderr, "qotc build: 缺少源文件（qotc build <源.qot>）\n");
        return 1;
    }
    if (out.empty()) {
        std::filesystem::path p(src);
        out = p.stem().string() + ".exe";
    }
    if (srcName.empty()) srcName = src;
    // 默认入口：QOT-MIR → QBE（与 qotc run 同一份 MIR 语义）。
    // 只有显式请求旧 C++ 后端形态（split/dll/native/safe/--emit-c）才走冻结旧路径。
    const bool legacyBackend = split || dll || nativeBackend || safeMode || !emitC.empty();
    if (!legacyBackend) {
        const int rc = qotc::mirBuildFile(src, out, !mirNoOwnership, color, keepAsm,
                                          mirStats || verbose);
        if (verbose) {
            std::fprintf(stderr, "[qotc] build %s -> %s\n", rc == 0 ? "OK" : "FAIL", out.c_str());
        }
        return rc;
    }
    if (dev) {
#ifdef _WIN32
        _putenv_s("QOT_AOT_DEV", "1");
#else
        setenv("QOT_AOT_DEV", "1", 1);
#endif
    }
    const auto t0 = std::chrono::steady_clock::now();
    // require 工程自动内联（单 TU / split / dll 三形态同一条规则）。
    if (!inlineMode && exeSourceMentionsRequire(src)) inlineMode = true;
    SplitBuildOpts bo;
    bo.opt = opt;
    bo.inlineMode = inlineMode;
    bo.color = color;
    bo.verbose = verbose;
    bo.force = force;
    bo.useCache = !noCache;
    bo.safeMode = safeMode || exeEnvOn("QOT_SAFE");
    bo.keepC = keepC;
    bo.jobs = jobs;
    bo.srcName = srcName;
    bo.moduleMap = moduleMap;
    bo.rtDir = rtDir;
    bo.emitC = emitC;
    int rc = 0;
    if (dll) {
        rc = buildDll(src, out, bo);
    } else if (split) {
        rc = buildSplit(src, out, bo);
    } else {
        // 单 TU：C 文本默认落在产物目录（`<stem>_gen.cpp`，index.py 既有契约）。
        std::string cPath;
        if (!nativeBackend) {
            const std::filesystem::path outAbs = std::filesystem::absolute(out);
            const std::string buildDir = outAbs.parent_path().empty()
                                             ? std::string(".")
                                             : outAbs.parent_path().string();
            cPath = emitC.empty()
                        ? (std::filesystem::path(buildDir) /
                           (outAbs.stem().string() + "_gen.cpp")).string()
                        : emitC;
        }
        rc = emitExe(src, out, opt, inlineMode, color, nativeBackend, srcName,
                     /*moduleMapPath=*/moduleMap, guiMode, rtDir,
                     /*useCache=*/!noCache, verbose, force, cPath,
                     safeMode || exeEnvOn("QOT_SAFE"));
    }
    if (verbose) {
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - t0)
                              .count();
        std::fprintf(stderr, "[qotc] %s  %.0f ms  (%s)\n", rc == 0 ? "OK  " : "FAIL",
                     ms, out.c_str());
    }
    return rc;
}


int runSource(int argc, char **argv);

int main(int argc, char** argv) {
#ifdef _WIN32
   
    if (::GetConsoleCP() != 65001 || ::GetConsoleOutputCP() != 65001) {
        ::SetConsoleCP(65001);          // CP_UTF8：键盘输入
        ::SetConsoleOutputCP(65001);    // CP_UTF8：stdout/stderr 显示
    }
#endif
    if (argc >= 2 && std::string(argv[1]) == "build") {
        return runBuild(argc, argv);
    }
    if (argc >= 2 && std::string(argv[1]) == "run") {
        return runSource(argc, argv);
    }
    if (argc >= 2 && (std::string(argv[1]) == "mirrun" || std::string(argv[1]) == "mirbuild")) {
        return qotc::runMirCli(argc, argv);
    }
    std::string in;
    std::string out;
    std::string emit;
    std::string selftest;
    std::string srcName;  // --srcname=：产物里记录的源路径（P6）
    std::string moduleMapPath;  // --module-map=：split 的函数→模块归属表（P6）
    // P6.5 --emit=exe：独立驱动（后端/资源/GUI 覆盖）。
    bool nativeFlag = false;
    int guiMode = 0;  // 0=自动 1=强制 GUI 2=强制非 GUI
    std::string rtDir;
    std::string stage = "lower";
    bool stageGiven = false;
    bool color = true;
    bool mirOwnership = true;
    bool runSema = false;
    bool opt = false;
    bool inlineMode = false;
    bool dllExports = false;
    bool safeMode = exeEnvOn("QOT_SAFE");

    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--version") {
            std::printf("qotc 0.1.0\n");
            return 0;
        }
        if (a == "--help" || a == "-h") {
            usage();
            return 0;
        }
        if (a.rfind("--in=", 0) == 0) {
            in = a.substr(5);
        } else if (a.rfind("--out=", 0) == 0) {
            out = a.substr(6);
        } else if (a.rfind("--emit=", 0) == 0) {
            emit = a.substr(7);
        } else if (a.rfind("--srcname=", 0) == 0) {
             srcName = a.substr(10);
        } else if (a.rfind("--module-map=", 0) == 0) {
            // P6：split TU 的函数→模块归属表（"函数名 模块名" 每行一条）。
            moduleMapPath = a.substr(13);
        } else if (a == "--native") {
            // P6.5：--emit=exe 走 native 后端（缺省 cpp；等价 QOT_AOT_BACKEND）。
            nativeFlag = true;
        } else if (a == "--gui") {
            guiMode = 1;
        } else if (a == "--no-gui") {
            guiMode = 2;
        } else if (a.rfind("--rt-dir=", 0) == 0) {
            // P6.5：运行时资源目录（qot_aot_runtime.h / qotrt.lib / gui_*.o）。
            rtDir = a.substr(9);
        } else if (a.rfind("--selftest=", 0) == 0) {
            selftest = a.substr(11);
        } else if (a.rfind("--stage=", 0) == 0) {
            stage = a.substr(8);
            stageGiven = true;
        } else if (a == "--sema") {
            runSema = true;
        } else if (a == "--opt") {
            opt = true;
        } else if (a == "--inline") {
            inlineMode = true;
        } else if (a == "--safe") {
            safeMode = true;
        } else if (a == "--dll") {
            dllExports = true;
        } else if (a == "--no-color") {
            color = false;
        } else if (a == "--no-ownership") {
            mirOwnership = false;
        } else {
            std::fprintf(stderr, "未知参数: %s\n", a.c_str());
            return 1;
        }
    }

    if (!selftest.empty()) {
        if (selftest == "pyfmt") return selftestPyfmt(in, out);
        if (selftest == "qbe") return selftestQbe(out);
        std::fprintf(stderr, "未知 --selftest=%s\n", selftest.c_str());
        return 1;
    }

    if (in.empty() || emit.empty()) {
        usage();
        return 1;
    }

    SourceFile src;
    Diag err;
    if (!src.load(in, &err)) {
        std::fprintf(stderr, "%s\n", err.format(color).c_str());
        return 1;
    }
    if (src.text().empty()) {
        // 与 parse_oning_gram 的「脚本内容为空」一致：stdout 一次 + stderr 一次。
        Diag d;
        d.code = 4000;
        d.level = Level::Error;
        d.message = "脚本内容为空";
        d.file = in;
        std::printf("%s\n", d.format(color).c_str());
        std::fprintf(stderr, "%s\n", d.format(color).c_str());
        if (!out.empty()) {
            std::FILE* f = std::fopen(out.c_str(), "wb");
            if (f) {
                const std::string line = "#ERROR\t4000\t脚本内容为空\n";
                std::fwrite(line.data(), 1, line.size(), f);
                std::fclose(f);
            }
        }
        return 1;
    }

    if (emit == "merged") return emitMerged(in, out);
    if (emit == "tokens") return emitTokens(src, out, color);
    if (emit == "ast") return emitAst(src, out, color, runSema);
    if (emit == "astopt") return emitAstopt(in, out, inlineMode, color);
    if (emit == "qtc") return emitQtc(in, out, opt, inlineMode, color);
    if (emit == "lir") return emitLir(in, out, opt, inlineMode, color, stage, false);
    if (emit == "qlir") return emitLir(in, out, opt, inlineMode, color, stage, true);
    if (emit == "cpp") {
        return emitCpp(in, out, opt, inlineMode, color, /*split=*/false,
                       dllExports, srcName, moduleMapPath, safeMode);
    }
    if (emit == "cppsplit") {
        return emitCpp(in, out, opt, inlineMode, color, /*split=*/true, false,
                       srcName, moduleMapPath, safeMode);
    }
    if (emit == "asm") {
        return emitAsm(in, out, opt, inlineMode, color, srcName);
    }
    if (emit == "mir" || emit == "qbe" || emit == "qasm") {
        return qotc::mirEmitFile(in, emit, out, mirOwnership, color);
    }
    if (emit == "exe") {
        std::string backendEnv = exeEnvStr("QOT_AOT_BACKEND");
        std::transform(backendEnv.begin(), backendEnv.end(), backendEnv.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        const bool nativeBackend = nativeFlag || backendEnv == "native";
        return emitExe(in, out, opt, inlineMode, color, nativeBackend, srcName,
                       moduleMapPath, guiMode, rtDir, /*useCache=*/false,
                       /*verbose=*/false, /*force=*/false,
                       /*cKeepPath=*/std::string(), safeMode);
    }
    if (emit == "none") {
        if (stageGiven) {
            // 中端计时入口：跑完整管线（到 --stage 指定档）但不落产物。
            return emitLir(in, out, opt, inlineMode, color, stage, false, /*noOut=*/true);
        }
        // 纯前端计时入口（不落产物）：parse(+sema)。
        Ast ast;
        Parser parser(src, &ast);
        try {
            const uint32_t root = parser.parseProgram();
            if (runSema) {
                Sema sema(&ast, dirOf(src.path()), src.path());
                if (!sema.analyze(root, false)) {
                    printSemaWarnings(sema.errors(), src.path(), sema.fatal());
                    if (sema.fatal()) return 1;
                }
            }
            return 0;
        } catch (const CompileError& e) {
            std::fprintf(stderr, "%s\n", e.diag.format(color).c_str());
            return 2;
        }
    }

    std::fprintf(stderr, "不支持的 --emit=%s（当前只实现 tokens）\n", emit.c_str());
    return 1;
}
