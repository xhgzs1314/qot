#include "qot/mir_driver.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "qot/ast_lower.h"
#include "qot/mir.h"
#include "qot/mir_interp.h"
#include "qot/mir_module.h"
#include "qot/pass_core.h"
#include "qot/passes.h"
#include "qot/qmod.h"
#include "qot/qbe_lower.h"
#include "qot/ty.h"
#include "qot/verify.h"
#include "qotc/ast.h"
#include "qotc/common.h"
#include "qotc/lexer.h"
#include "qotc/macro.h"
#include "qotc/parser.h"
#include "qotc/proto.h"
#include "qotc/sema.h"

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace qotc {
namespace {

std::string dirOf(const std::string& path) {
    const size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) return ".";
    if (pos == 0) return path.substr(0, 1);
    return path.substr(0, pos);
}

std::string exeDir() {
#ifdef _WIN32
    char buf[4096];
    const DWORD n = GetModuleFileNameA(nullptr, buf, (DWORD)sizeof(buf));
    if (n == 0 || n >= sizeof(buf)) return ".";
    return std::filesystem::path(buf).parent_path().string();
#else
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    buf[n] = '\0';
    return std::filesystem::path(buf).parent_path().string();
#endif
}

bool fileExists(const std::string& p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}

std::string findRuntimeFile(const std::string& name) {
    const std::string ed = exeDir();
    std::vector<std::string> cands = {ed + "/runtime/" + name, ed + "/" + name,
                                      ed + "/../qotc/runtime/" + name,
                                      "qotc/runtime/" + name};
    for (const std::string& c : cands) {
        if (fileExists(c)) return c;
    }
    return std::string();
}

int spawnWait(const std::vector<std::string>& argv) {
    if (argv.empty()) return 127;
#ifdef _WIN32
    std::vector<const char*> args;
    for (const auto& a : argv) args.push_back(a.c_str());
    args.push_back(nullptr);
    const intptr_t rc = _spawnvp(_P_WAIT, args[0], args.data());
    return rc < 0 ? 127 : static_cast<int>(rc);
#else
    std::string cmd;
    for (const auto& a : argv) {
        if (!cmd.empty()) cmd.push_back(' ');
        cmd += "\"" + a + "\"";
    }
    return std::system(cmd.c_str());
#endif
}

struct Pipeline {
    std::unique_ptr<MirModule> module;
    TyInterner tys;
    std::string error;
    int exit_code = 2;
};

// AST 前端 + AST→MIR + PassManager（每个 pass 后强制 verify）。
bool buildMirPipeline(const std::string& in, bool ownership, bool color, Pipeline& pl) {
    SourceFile src;
    Diag err;
    if (!src.load(in, &err)) {
        std::fprintf(stderr, "%s\n", err.format(color).c_str());
        return false;
    }
    if (src.text().empty()) {
        std::fprintf(stderr, "%s\n", Diag{4000, Level::Error, "脚本内容为空", in, 0}.format(color).c_str());
        return false;
    }
    Ast ast;
    Parser parser(src, &ast);
    try {
        uint32_t root = parser.parseProgram();
        QmodError qerr;
        if (!qmodLoadAndMerge(in, ast, &root, &qerr)) {
            Diag d;
            d.code = 4000;
            d.level = Level::Error;
            d.message = qerr.message;
            d.file = in;
            std::fprintf(stderr, "%s\n", d.format(color).c_str());
            return false;
        }
        Sema sema(&ast, dirOf(in), in);
        if (!sema.analyze(root, false)) {
            if (sema.fatal()) {
                for (const std::string& m : sema.errors()) {
                    Diag d;
                    d.code = 4000;
                    d.level = Level::Error;
                    d.message = m;
                    d.file = in;
                    std::fprintf(stderr, "%s\n", d.format(color).c_str());
                }
                return false;
            }
        }
        MacroExpander macro(&ast, in);
        root = macro.expand(root);
        ProtoBinder binder(&ast);
        root = binder.bind(root);
        MirLowerResult lr = lowerAstToMir(ast, root, pl.tys);
        if (!lr.ok) {
            Diag d;
            d.code = 4000;
            d.level = Level::Error;
            d.message = lr.error;
            d.file = in;
            d.line = static_cast<int>(lr.line);
            std::fprintf(stderr, "%s\n", d.format(color).c_str());
            return false;
        }
        pl.module = std::move(lr.module);
    } catch (const CompileError& e) {
        std::fprintf(stderr, "%s\n", e.diag.format(color).c_str());
        return false;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[错误] [4000] %s\n", e.what());
        return false;
    }

    PassManager pm;
    try {
        register_core_passes(pm);
    } catch (const std::exception& e) {
        pl.error = std::string("pass 注册失败: ") + e.what();
        return false;
    }
    PassContext ctx;
    ctx.types = &pl.tys;
    ctx.diag = nullptr;
    ctx.module = pl.module.get();
    PassOptions popts;
    // Round 3 起默认开启 ownership_elaborate（真实 RC 运行期已落地）。
    popts.enable("ownership_elaborate", ownership);

    for (FuncDecl& fd : pl.module->funcs()) {
        if (fd.is_builtin || fd.is_extern) continue;
        // 先校验 lower 产出的 PreOwnership body
        VerifyOptions vo;
        vo.types = &pl.tys;
        VerifyResult vr = verify_body(fd.body, "lower", fd.body.phase, nullptr, vo);
        if (!vr.ok()) {
            pl.error = "函数 " + fd.name + " 的 MIR 未通过 verify(lower): " + vr.errors.front().message;
            return false;
        }
        try {
            PassRunResult pr = pm.run(ctx, fd.body, popts);
            if (!pr.ok()) {
                pl.error = "函数 " + fd.name + " 的 pass '" + pr.failed_pass + "' 失败: " + pr.error;
                return false;
            }
        } catch (const MirError& e) {
            pl.error = "函数 " + fd.name + " 的 pass 失败: " + e.what();
            return false;
        }
    }
    return true;
}

int emitAsmAndBuild(const Pipeline& pl, const std::string& out, const std::string& keepAsmPath,
                    bool color) {
    QbeLowerResult ilr = mirToQbeIl(*pl.module, pl.module->entry_id());
    if (!ilr.ok) {
        std::fprintf(stderr, "[错误] [4000] MIR→QBE 下降失败: %s\n", ilr.error.c_str());
        return 2;
    }
    QbeCompileResult cr = qbeCompileIl(ilr.il, "amd64_win");
    if (!cr.ok) {
        std::fprintf(stderr, "[错误] [4000] QBE 编译失败: %s\n", cr.error.c_str());
        return 2;
    }
    if (!keepAsmPath.empty()) {
        std::FILE* f = std::fopen(keepAsmPath.c_str(), "wb");
        if (f) {
            std::fwrite(cr.asm_text.data(), 1, cr.asm_text.size(), f);
            std::fclose(f);
        }
    }
    std::error_code ec;
    const std::string pid =
        std::to_string(static_cast<long long>(
#ifdef _WIN32
                           _getpid()
#else
                           getpid()
#endif
                           ));
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path(ec) / ("qotc_mir_" + pid);
    std::filesystem::create_directories(tmp, ec);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code e;
            std::filesystem::remove_all(p, e);
        }
    } cleanup{tmp};
    const std::string asmPath = (tmp / "gen.s").string();
    const std::string objPath = (tmp / "gen.o").string();
    {
        std::FILE* f = std::fopen(asmPath.c_str(), "wb");
        if (!f) {
            std::fprintf(stderr, "无法写入临时汇编 %s\n", asmPath.c_str());
            return 1;
        }
        std::fwrite(cr.asm_text.data(), 1, cr.asm_text.size(), f);
        std::fclose(f);
    }
    const char* cxxEnv = std::getenv("QOT_CXX");
    const std::string gxx = cxxEnv && *cxxEnv ? cxxEnv : "g++";
    if (spawnWait({gxx, "-c", asmPath, "-o", objPath}) != 0 || !fileExists(objPath)) {
        std::fprintf(stderr, "汇编失败（%s）\n", asmPath.c_str());
        return 1;
    }
    const std::string rtBridge = findRuntimeFile("libqotmir_rt.a");
    const std::string rtLib = findRuntimeFile("qotrt.lib");
    if (rtBridge.empty() || rtLib.empty()) {
        std::fprintf(stderr,
                     "找不到 MIR/QOT 运行时库（libqotmir_rt.a / qotrt.lib）；请先构建 qotc 运行时\n");
        return 1;
    }
    std::error_code ec2;
    std::filesystem::path outAbs = std::filesystem::absolute(out, ec2);
    if (ec2) outAbs = std::filesystem::path(out);
    if (!outAbs.parent_path().empty())
        std::filesystem::create_directories(outAbs.parent_path(), ec2);
    std::vector<std::string> cmd = {gxx, "-O0", objPath, rtBridge, rtLib, "-o", outAbs.string()};
#ifdef _WIN32
    cmd.push_back("-lws2_32");
    cmd.push_back("-lsecur32");
    cmd.push_back("-lcrypt32");
#else
    cmd.push_back("-lm");
#endif
    if (spawnWait(cmd) != 0 || !fileExists(outAbs.string())) {
        std::fprintf(stderr, "链接失败（%s）\n", outAbs.string().c_str());
        (void)color;
        return 1;
    }
    return 0;
}

}  // namespace

int mirRunFile(const std::string& in, bool ownership, bool color) {
    Pipeline pl;
    if (!buildMirPipeline(in, ownership, color, pl)) {
        if (!pl.error.empty()) std::fprintf(stderr, "[错误] [4000] %s\n", pl.error.c_str());
        return 2;
    }
    MirInterpResult r = mirInterpRun(*pl.module, pl.module->entry_id());
    if (!r.ok) {
        std::fprintf(stderr, "[错误] [%d] %s\n", r.exit_code, r.error.c_str());
        return r.exit_code ? r.exit_code : 3;
    }
    return 0;
}

int mirBuildFile(const std::string& in, const std::string& out, bool ownership, bool color,
                 const std::string& keepAsmPath) {
    Pipeline pl;
    if (!buildMirPipeline(in, ownership, color, pl)) {
        if (!pl.error.empty()) std::fprintf(stderr, "[错误] [4000] %s\n", pl.error.c_str());
        return 2;
    }
    return emitAsmAndBuild(pl, out, keepAsmPath, color);
}

int mirEmitFile(const std::string& in, const std::string& what, const std::string& out,
                bool ownership, bool color) {
    Pipeline pl;
    if (!buildMirPipeline(in, ownership, color, pl)) {
        if (!pl.error.empty()) std::fprintf(stderr, "[错误] [4000] %s\n", pl.error.c_str());
        return 2;
    }
    std::string text;
    if (what == "mir") {
        std::ostringstream os;
        for (const FuncDecl& fd : pl.module->funcs()) {
            if (fd.is_builtin || fd.is_extern) continue;
            os << "// func " << fd.name << "\n" << dump_body(fd.body) << "\n";
        }
        text = os.str();
    } else if (what == "qbe") {
        QbeLowerResult r = mirToQbeIl(*pl.module, pl.module->entry_id());
        if (!r.ok) {
            std::fprintf(stderr, "[错误] [4000] MIR→QBE 下降失败: %s\n", r.error.c_str());
            return 2;
        }
        text = r.il;
    } else if (what == "qasm") {
        QbeLowerResult r = mirToQbeIl(*pl.module, pl.module->entry_id());
        if (!r.ok) {
            std::fprintf(stderr, "[错误] [4000] MIR→QBE 下降失败: %s\n", r.error.c_str());
            return 2;
        }
        QbeCompileResult cr = qbeCompileIl(r.il, "amd64_win");
        if (!cr.ok) {
            std::fprintf(stderr, "[错误] [4000] QBE 编译失败: %s\n", cr.error.c_str());
            return 2;
        }
        text = cr.asm_text;
    } else {
        std::fprintf(stderr, "未知 MIR 产物: %s\n", what.c_str());
        return 1;
    }
    if (out.empty()) {
        std::fwrite(text.data(), 1, text.size(), stdout);
    } else {
        std::FILE* f = std::fopen(out.c_str(), "wb");
        if (!f) {
            std::fprintf(stderr, "无法写入输出文件: %s\n", out.c_str());
            return 1;
        }
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    }
    return 0;
}

int runMirCli(int argc, char** argv) {
    const std::string cmd = argv[1];
    std::string in;
    std::string out;
    std::string keepAsm;
    bool ownership = true;
    bool color = true;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--ownership") ownership = true;
        else if (a == "--no-ownership") ownership = false;
        else if (a == "--no-color") color = false;
        else if (a == "-o" && i + 1 < argc) out = argv[++i];
        else if (a.rfind("-o", 0) == 0 && a.size() > 2) out = a.substr(2);
        else if (a.rfind("--emit-asm=", 0) == 0) keepAsm = a.substr(11);
        else if (a == "-h" || a == "--help") {
            std::printf(
                "用法:\n"
                "  qotc mirrun <源.qot> [--no-ownership]\n"
                "  qotc mirbuild <源.qot> -o <输出.exe> [--no-ownership] [--emit-asm=<gen.s>]\n");
            return 0;
        } else if (!a.empty() && a[0] == '-') {
            std::fprintf(stderr, "%s: 未知选项 %s\n", cmd.c_str(), a.c_str());
            return 1;
        } else if (in.empty()) {
            in = a;
        } else {
            std::fprintf(stderr, "%s: 多余参数 %s\n", cmd.c_str(), a.c_str());
            return 1;
        }
    }
    if (in.empty()) {
        std::fprintf(stderr, "%s: 缺少源文件\n", cmd.c_str());
        return 1;
    }
    if (cmd == "mirrun") return mirRunFile(in, ownership, color);
    if (cmd == "mirbuild") {
        if (out.empty()) out = std::filesystem::path(in).stem().string() + ".exe";
        return mirBuildFile(in, out, ownership, color, keepAsm);
    }
    std::fprintf(stderr, "未知子命令 %s\n", cmd.c_str());
    return 1;
}

}  // namespace qotc
