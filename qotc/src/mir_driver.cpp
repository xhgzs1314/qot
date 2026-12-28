#include "qot/mir_driver.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "qot/ast_lower.h"
#include "qot/mir.h"
#include "qot/mir_interp.h"
#include "qot/mir_module.h"
#include "qot/mir_rt.h"
#include "qot/pass_core.h"
#include "qot/pass_specialize.h"
#include "qot/passes.h"
#include "qot/qfunc_cache.h"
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

namespace {
// 后端目标三元组（平台唯一真相：调用约定与 unwind 元数据按它分派）。
const char* nativeQbeTarget() { return qotc::qbeNativeTarget(); }
}  // namespace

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
    std::vector<std::string> names = {name};
#ifndef _WIN32
    // Linux 侧运行时库用 lib*.a 命名（与 Makefile/ensure_qotrt 一致）
    if (name == "qotrt.lib") names.push_back("libqotrt.a");
#endif
    std::vector<std::string> cands;
    for (const std::string& n : names) {
        cands.push_back(ed + "/runtime/" + n);
        cands.push_back(ed + "/" + n);
        cands.push_back(ed + "/../qotc/runtime/" + n);
        cands.push_back("qotc/runtime/" + n);
    }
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

// AST 前端 + AST→MIR + 模块级受控单态化（不做函数级 pass）。
bool lowerMirProgram(const std::string& in, bool color, Pipeline& pl) {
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
        pass_specialize_module(*pl.module, pl.tys, nullptr);
    } catch (const CompileError& e) {
        std::fprintf(stderr, "%s\n", e.diag.format(color).c_str());
        return false;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[错误] [4000] %s\n", e.what());
        return false;
    }
    return true;
}

// PassManager 分两阶段：front（ty_lattice→inline→specialize→opt，跨函数可读 Body）
// 与 back（ownership_elaborate，单函数无跨函数依赖，可并发执行）。
void buildPassManagers(PassManager& front, PassManager& back) {
    register_core_passes(front);
    PassInfo own;
    own.name = "ownership_elaborate";
    own.policy = PassPolicy::Required;
    own.run = pass_ownership_elaborate;
    back.add(own);
}

// 顺序管线（mirrun / --emit=mir|qbe|qasm 使用；直译器需保留全部 Body）。
bool buildMirPipeline(const std::string& in, bool ownership, bool color, Pipeline& pl) {
    if (!lowerMirProgram(in, color, pl)) return false;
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
    popts.enable("ownership_elaborate", ownership);
    for (uint32_t fi = 0; fi < pl.module->count(); ++fi) {
        FuncDecl& fd = pl.module->func(FuncId(fi));
        if (fd.is_builtin || fd.is_extern) continue;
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

struct AotStats {
    uint32_t funcs = 0;
    uint32_t hits = 0;
    uint32_t compiled = 0;
    uint32_t released = 0;
    double parallel_ms = 0.0;
    uint32_t workers = 0;
};

// QBE 每次库调用都从 .Lfp0/.LbbN（SysV）或 Lfp0/LbbN（Win64）重新编号；
// 按 FuncId 给局部标签加前缀（含 "Lfp0" 浮点常量引用），使各函数独立编译的
// 汇编片段可安全拼装进同一 gen.s（不碰撞、无需 N 次汇编进程）。
void prefixLocalLabels(std::string& asmText, uint32_t fid) {
    const std::string tag = "f" + std::to_string(fid) + "_";
    for (size_t p = 0; p < asmText.size();) {
        const size_t start = p;
        if (asmText[p] == '.') ++p;
        if (p < asmText.size() && asmText[p] == 'L') {
            size_t q = p + 1;
            while (q < asmText.size() && std::isalpha(static_cast<unsigned char>(asmText[q])))
                ++q;
            size_t r = q;
            while (r < asmText.size() && std::isdigit(static_cast<unsigned char>(asmText[r])))
                ++r;
            const bool prevOk = start == 0 ||
                                (!std::isalnum(static_cast<unsigned char>(asmText[start - 1])) &&
                                 asmText[start - 1] != '_');
            if (q > p + 1 && r > q && prevOk) {
                asmText.insert(p + 1, tag);
                p = p + 1 + tag.size();
                continue;
            }
        }
        ++p;
    }
}

// AOT 管线：qmodFuncKey 函数级磁盘缓存 + 函数级并发编译（编完立即释放 IR）。
bool buildMirForAot(const std::string& in, bool ownership, bool color,
                    Pipeline& pl, std::string& asmOut, AotStats& st) {
    if (!lowerMirProgram(in, color, pl)) return false;
    PassManager front, back;
    try {
        buildPassManagers(front, back);
    } catch (const std::exception& e) {
        pl.error = std::string("pass 注册失败: ") + e.what();
        return false;
    }
    PassContext ctx;
    ctx.types = &pl.tys;
    ctx.diag = nullptr;
    ctx.module = pl.module.get();
    PassOptions poptsFront;
    poptsFront.enable("ownership_elaborate", false);

    const std::string target = nativeQbeTarget();
    const uint64_t depIface = qmodDepInterfaceHash();
    const uint32_t flags = (ownership ? 1u : 0u) | (target == "amd64_win" ? 2u : 0u);
    const uint32_t nFuncs = pl.module->count();
    std::vector<uint64_t> keys(nFuncs, 0);
    std::vector<std::string> fragments(nFuncs);
    std::vector<uint8_t> isHit(nFuncs, 0);
    std::vector<uint32_t> userFuncs;
    for (uint32_t fi = 0; fi < nFuncs; ++fi) {
        const FuncDecl& fd = pl.module->func(FuncId(fi));
        if (fd.is_builtin || fd.is_extern) continue;
        userFuncs.push_back(fi);
        ++st.funcs;
        keys[fi] = qfuncCacheKey(
            qfuncMirHash(*pl.module, fd, fi, target, depIface, flags), depIface);
        if (qfuncCacheLoad(keys[fi], fragments[fi])) {
            isHit[fi] = 1;
            ++st.hits;
        }
    }

    // 阶段 A：仅对未命中函数顺序执行 front passes；此阶段所有 Body 保持存活供 inline 读取。
    std::vector<uint32_t> misses;
    auto nodeCount = [&](uint32_t fi) -> uint32_t {
        const Body& b = pl.module->func(FuncId(fi)).body;
        uint32_t n = 0;
        for (uint32_t bi = 0; bi < b.blocks.len(); ++bi)
            n += static_cast<uint32_t>(b.blocks[BlockId(bi)].statements.size()) + 1;
        return n;
    };
    for (uint32_t fi : userFuncs) {
        if (isHit[fi]) continue;
        FuncDecl& fd = pl.module->func(FuncId(fi));
        VerifyOptions vo;
        vo.types = &pl.tys;
        VerifyResult vr = verify_body(fd.body, "lower", fd.body.phase, nullptr, vo);
        if (!vr.ok()) {
            pl.error = "函数 " + fd.name + " 的 MIR 未通过 verify(lower): " + vr.errors.front().message;
            return false;
        }
        try {
            PassRunResult pr = front.run(ctx, fd.body, poptsFront);
            if (!pr.ok()) {
                pl.error = "函数 " + fd.name + " 的 pass '" + pr.failed_pass + "' 失败: " + pr.error;
                return false;
            }
        } catch (const MirError& e) {
            pl.error = "函数 " + fd.name + " 的 pass 失败: " + e.what();
            return false;
        }
        misses.push_back(fi);
    }

    // 阶段 B：按节点数降序入队，worker = CPU 核数（上限 12）；
    // 每个函数编完即写盘缓存并 swap 释放 MIR Body。
    std::sort(misses.begin(), misses.end(),
              [&](uint32_t a, uint32_t b) { return nodeCount(a) > nodeCount(b); });
    const uint32_t hw = std::thread::hardware_concurrency();
    const uint32_t workers = std::max(1u, std::min(hw ? hw : 1u, 12u));
    st.workers = workers;
    std::atomic<uint32_t> next(0);
    std::atomic<bool> failed(false);
    std::mutex errMu;
    auto t0 = std::chrono::steady_clock::now();
    auto worker = [&]() {
        while (!failed.load()) {
            const uint32_t idx = next.fetch_add(1);
            if (idx >= misses.size()) break;
            const uint32_t fi = misses[idx];
            FuncDecl& fd = pl.module->func(FuncId(fi));
            try {
                if (ownership) {
                    PassRunResult pr = back.run(ctx, fd.body, poptsFront);
                    if (!pr.ok()) {
                        std::lock_guard<std::mutex> lk(errMu);
                        pl.error = "函数 " + fd.name + " 的 ownership_elaborate 失败: " + pr.error;
                        failed.store(true);
                        return;
                    }
                }
                std::string il, err;
                if (!qbeLowerFunctionFragment(*pl.module, fd, il, err)) {
                    std::lock_guard<std::mutex> lk(errMu);
                    pl.error = "函数 " + fd.name + " 的 MIR→QBE 下降失败: " + err;
                    failed.store(true);
                    return;
                }
                QbeCompileResult cr = qbeCompileIl(il, target);
                if (!cr.ok) {
                    std::lock_guard<std::mutex> lk(errMu);
                    pl.error = "函数 " + fd.name + " 的 QBE 编译失败: " + cr.error;
                    failed.store(true);
                    return;
                }
                prefixLocalLabels(cr.asm_text, fi);
                qfuncCacheStore(keys[fi], cr.asm_text);
                fragments[fi] = std::move(cr.asm_text);
                fd.body = Body{};  // 编完立即释放 IR
                ++st.released;
                ++st.compiled;
            } catch (const MirError& e) {
                std::lock_guard<std::mutex> lk(errMu);
                pl.error = "函数 " + fd.name + " 的并发编译失败: " + e.what();
                failed.store(true);
                return;
            }
        }
    };
    std::vector<std::thread> pool;
    pool.reserve(workers);
    for (uint32_t w = 0; w < workers; ++w) pool.emplace_back(worker);
    for (auto& th : pool) th.join();
    st.parallel_ms = std::chrono::duration<double, std::milli>(
                         std::chrono::steady_clock::now() - t0).count();
    if (failed.load()) return false;

    // 命中缓存的函数也立即释放其 IR（无需继续参与后端）。
    for (uint32_t fi : userFuncs) {
        if (!isHit[fi]) continue;
        pl.module->func(FuncId(fi)).body = Body{};
        ++st.released;
    }

    std::string globalsIl, err;
    if (!qbeLowerGlobals(*pl.module, pl.module->entry_id(), globalsIl, err)) {
        pl.error = "全局表/包装 QBE 下降失败: " + err;
        return false;
    }
    QbeCompileResult gcr = qbeCompileIl(globalsIl, target);
    if (!gcr.ok) {
        pl.error = "全局表/包装 QBE 编译失败: " + gcr.error;
        return false;
    }
    asmOut = gcr.asm_text;
    for (uint32_t fi : userFuncs) asmOut += fragments[fi];
    return true;
}

int emitAsmAndBuild(const Pipeline& pl, const std::string& asmText,
                    const std::string& out, const std::string& keepAsmPath, bool color) {
    if (!keepAsmPath.empty()) {
        std::FILE* f = std::fopen(keepAsmPath.c_str(), "wb");
        if (f) {
            std::fwrite(asmText.data(), 1, asmText.size(), f);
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
        std::fwrite(asmText.data(), 1, asmText.size(), f);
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
    // Win64 默认 1MB 主线程栈；5000 层 MIR 递归（depth 上限口径）会先于
    // qotmir_depth_enter 报错触发栈溢出。显式扩到 8MB（与 Linux 默认一致）。
    cmd.push_back("-Wl,--stack,8388608");
    cmd.push_back("-lws2_32");
    cmd.push_back("-lsecur32");
    cmd.push_back("-lcrypt32");
#else
    cmd.push_back("-lssl");
    cmd.push_back("-lcrypto");
    cmd.push_back("-lpthread");
    cmd.push_back("-lm");
    cmd.push_back("-ldl");
#endif
    if (spawnWait(cmd) != 0 || !fileExists(outAbs.string())) {
        std::fprintf(stderr, "链接失败（%s）\n", outAbs.string().c_str());
        (void)color;
        return 1;
    }
    return 0;
}

}  // namespace

namespace {
// 解释器模式的类元数据注册（AOT 由生成 main 包装在程序内注册）。
void registerModuleClasses(const MirModule& mod) {
    const int32_t nfids = static_cast<int32_t>(mod.field_names.size());
    const int32_t nmids = static_cast<int32_t>(mod.method_names.size());
    std::vector<int32_t> foff(static_cast<size_t>(nfids > 0 ? nfids : 0), -1);
    std::vector<int32_t> mfns(static_cast<size_t>(nmids > 0 ? nmids : 0), -1);
    for (uint32_t tid = 0; tid < static_cast<uint32_t>(mod.classes.size()); ++tid) {
        const ClassMeta& cm = mod.classes[tid];
        std::fill(foff.begin(), foff.end(), -1);
        std::fill(mfns.begin(), mfns.end(), -1);
        for (size_t j = 0; j < cm.fields.size(); ++j) {
            const int32_t fid = mod.field_id(cm.fields[j]);
            if (fid >= 0 && fid < nfids) foff[static_cast<size_t>(fid)] = static_cast<int32_t>(j);
        }
        for (const auto& mn : cm.methods) {
            const int32_t mid = mod.method_id(mn.first);
            if (mid >= 0 && mid < nmids) mfns[static_cast<size_t>(mid)] = static_cast<int32_t>(mn.second.value);
        }
        qotmir_register_class(static_cast<int32_t>(tid), cm.name.c_str(),
                              static_cast<int32_t>(cm.fields.size()), nfids,
                              nfids > 0 ? foff.data() : nullptr, nmids,
                              nmids > 0 ? mfns.data() : nullptr);
    }
}
}  // namespace

int mirRunFile(const std::string& in, bool ownership, bool color) {
    Pipeline pl;
    if (!buildMirPipeline(in, ownership, color, pl)) {
        if (!pl.error.empty()) std::fprintf(stderr, "[错误] [4000] %s\n", pl.error.c_str());
        return 2;
    }
    registerModuleClasses(*pl.module);
    MirInterpResult r = mirInterpRun(*pl.module, pl.module->entry_id());
    if (!r.ok) {
        std::fprintf(stderr, "[错误] [%d] %s\n", r.err_code, r.error.c_str());
        return r.exit_code ? r.exit_code : 3;
    }
    return 0;
}

int mirBuildFile(const std::string& in, const std::string& out, bool ownership, bool color,
                 const std::string& keepAsmPath, bool stats) {
    Pipeline pl;
    AotStats st;
    std::string asmText;
    if (!buildMirForAot(in, ownership, color, pl, asmText, st)) {
        if (!pl.error.empty()) std::fprintf(stderr, "[错误] [4000] %s\n", pl.error.c_str());
        return 2;
    }
    if (stats) {
        std::fprintf(stderr,
                     "[mirbuild] funcs=%u cache_hit=%u compiled=%u released_ir=%u "
                     "workers=%u parallel=%.1fms\n",
                     st.funcs, st.hits, st.compiled, st.released, st.workers, st.parallel_ms);
    }
    return emitAsmAndBuild(pl, asmText, out, keepAsmPath, color);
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
        QbeCompileResult cr = qbeCompileIl(r.il, nativeQbeTarget());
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
    bool stats = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--ownership") ownership = true;
        else if (a == "--no-ownership") ownership = false;
        else if (a == "--no-color") color = false;
        else if (a == "--mir-stats") stats = true;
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
        return mirBuildFile(in, out, ownership, color, keepAsm, stats);
    }
    std::fprintf(stderr, "未知子命令 %s\n", cmd.c_str());
    return 1;
}

}  // namespace qotc
