// QOT C 后端产物发射（lir_cgen 的 _emit_obj_table / generate / split TU 三件套）。
#include <algorithm>
#include <functional>
#include <set>
#include <string>

#include "qotc/cgen.h"

namespace qotc {

namespace {

void emitObjTable(Cgen* cg, const std::function<void(const std::string&)>& E) {
    const LirProgram* prog = cg->prog;
    if (!prog->hasObjMeta || prog->objmeta.classes.empty()) {
        E("QTypeDesc qotrt_types[1] = { { \"\", 0, nullptr, nullptr } };");
        E("int qotrt_ntypes = 0;");
        return;
    }
    const LirObjMeta& meta = prog->objmeta;
    const int nf = (int)meta.nfields;
    const int nm = (int)meta.nmethods;
    for (int k = 0; k < (int)meta.classes.size(); k++) {
        const LirObjClass& cls = meta.classes[(size_t)k];
        // foff：全局 fid → 该类的字段偏移（-1 = 无该字段）
        std::vector<std::string> foff((size_t)std::max(1, nf), "-1");
        for (int off = 0; off < (int)cls.fields.size(); off++) {
            auto it = meta.fieldIds.find(cls.fields[(size_t)off]);
            if (it != meta.fieldIds.end() && 0 <= it->second && it->second < std::max(1, nf)) {
                foff[(size_t)it->second] = std::to_string(off);
            }
        }
        std::string joined;
        for (size_t j = 0; j < foff.size(); j++) {
            if (j) joined += ", ";
            joined += foff[j];
        }
        E(fmtQotc("static const int32_t qot_t%d_foff[%d] = { %s };", k,
                  std::max(1, nf), joined.c_str()));
        // mfns：全局 mid → 方法函数指针（0 = 无该方法）
        std::vector<std::string> mfns((size_t)std::max(1, nm), "(QotCloFn)0");
        for (const auto& mv : cls.methods) {
            auto it = meta.methodIds.find(mv.first);
            if (it != meta.methodIds.end() && 0 <= it->second &&
                it->second < std::max(1, nm)) {
                mfns[(size_t)it->second] = "(QotCloFn)" + cg->symbolByName(mv.second);
            }
        }
        std::string mjoined;
        for (size_t j = 0; j < mfns.size(); j++) {
            if (j) mjoined += ", ";
            mjoined += mfns[j];
        }
        E(fmtQotc("static const QotCloFn qot_t%d_mfns[%d] = { %s };", k,
                  std::max(1, nm), mjoined.c_str()));
    }
    E(fmtQotc("QTypeDesc qotrt_types[%d] = {", (int)meta.classes.size()));
    for (int k = 0; k < (int)meta.classes.size(); k++) {
        const LirObjClass& cls = meta.classes[(size_t)k];
        E(fmtQotc("  { \"%s\", %d, qot_t%d_foff, qot_t%d_mfns },", cls.name.c_str(),
                  (int)cls.fields.size(), k, k));
    }
    E("};");
    E(fmtQotc("int qotrt_ntypes = %d;", (int)meta.classes.size()));
}

// GUI 内置（vg_*）原型：实现独立成 TU，runtime.h 不含 GUI。
void collectVgProtos(const LirProgram& prog, std::set<std::string>* vg) {
    for (const LirFunction* f : prog.allFuncs()) {
        const std::vector<std::string>& nt = f->name_table;
        for (const LirInstr& i : f->instrs) {
            if (i.op == LIR_CALL_BUILTIN && 0 <= i.name_idx && i.name_idx < (int)nt.size()) {
                const std::string& nm = nt[(size_t)i.name_idx];
                if (nm.compare(0, 3, "vg_") == 0) vg->insert(nm);
            }
        }
    }
}

void emitVgProtos(const std::set<std::string>& vg,
                  const std::function<void(const std::string&)>& E) {
    if (vg.empty()) return;
    E("/* GUI 内置原型（实现：ot-asset/c/wingui/qotrt_gui.cpp）*/");
    E("extern \"C\" {");
    for (const std::string& n : vg) {
        E(fmtQotc("V16 qotrt_%s(V16 *args, int argc);", n.c_str()));
    }
    E("}");
    E("");
}

void emitCloTable(Cgen* cg, const std::function<void(const std::string&)>& E) {
    if (!cg->cloIndex.empty()) {
        E(fmtQotc("QotCloFn qot_clo_fns[%d] = {", (int)cg->cloIndex.size()));
        for (const auto& kv : cg->cloIndex) {  // std::map：按名升序（= sorted)
            E(fmtQotc("  %s,", cg->symbolByName(kv.first).c_str()));
        }
        E("};");
    } else {
        E("QotCloFn qot_clo_fns[1] = { (QotCloFn)0 };");
    }
    E(fmtQotc("int qotrt_clo_count = %d;", (int)cg->cloIndex.size()));
}

void emitMainEntry(const std::function<void(const std::string&)>& E) {
    E("int main(int argc, char **argv) {");
    E("  qotrt_init_args(argc, argv); // P0.2 args_get：脚本参数注册（argv[1..]）");
    E("  qotrt_init_limits();");
    E("  qotrt_init_consts();");
    E("  V16 r;");
    E("  qot_main(&r, (V16*)0, 0);");
    E("  return 0;");
    E("}");
}

void emitDllExports(const std::function<void(const std::string&)>& E) {
    // —— 宿主加载形态（AgrtEngine）：无 main，改发射 extern "C" 导出桥。
    // 桥实现必须放在文件尾（qot_main / qot_clo_fns 已全部定义），且复刻
    // qotrt_clo_call 的守卫链（not_callable / depth），语义零新增。
    E("#ifdef __cplusplus");
    E("extern \"C\" {");
    E("#endif");
    E("__declspec(dllexport) void qot_dll_init(int argc, char **argv);");
    E("__declspec(dllexport) void qot_dll_run_main(void);");
    E("__declspec(dllexport) int qot_dll_clo_count(void);");
    E("__declspec(dllexport) void qot_dll_call(void *clov, void *args, int argc, void *ret);");
    E("__declspec(dllexport) void **qot_dll_clo_table(void);");
    E("#ifdef __cplusplus");
    E("}");
    E("#endif");
    E("void qot_dll_init(int argc, char **argv) {");
    E("  qotrt_init_args(argc, argv); // P0.2 args_get：脚本参数注册（argv[1..]）");
    E("  qotrt_init_limits();");
    E("  qotrt_init_consts();");
    E("}");
    E("void qot_dll_run_main(void) { V16 r; qot_main(&r, (V16 *)0, 0); }");
    E("int qot_dll_clo_count(void) { return qotrt_clo_count; }");
    E("void **qot_dll_clo_table(void) { return (void **)qot_clo_fns; }");
    E("void qot_dll_call(void *clov_p, void *args_p, int argc, void *ret_p) {");
    E("  V16 clov = *(V16 *)clov_p;");
    E("  if (clov.t != VT_CLOSURE) qotrt_fail_not_callable(clov.t);");
    E("  QClosure *c = (QClosure *)clov.u.p;");
    E("  if (c->fn < 0 || c->fn >= qotrt_clo_count) qotrt_fail_not_callable(VT_CLOSURE);");
    E("  if (qotrt_cb_depth + 1 > qotrt_max_depth) qotrt_fail_depth(qotrt_cb_depth + 1);");
    E("  V16 r;");
    E("  qotrt_cb_depth++;");
    E("  qot_clo_fns[c->fn](&r, (V16 *)args_p, argc, qotrt_cb_depth + 1, c->env);");
    E("  qotrt_cb_depth--;");
    E("  if (ret_p) *(V16 *)ret_p = r;");
    E("}");
}

std::string slashPath(const std::string& p) {
    std::string s = p;
    for (char& c : s) {
        if (c == '\\') c = '/';
    }
    return s;
}

// QOT_RT_SPLIT 状态定义块：40 个单实例运行时状态（与 runtime 头的
// #ifdef QOT_RT_SPLIT extern 声明逐项配对；初值照抄头内原 static 定义）。
const char* const kRtStateDefs[] = {
    "QotrtPool qotrt_pool = { {0}, nullptr, 0 };",
    "QotrtArenaMark qotrt_arena_stack[8];",
    "int qotrt_arena_sp = 0;",
    "QotrtLanding *qotrt_landings = nullptr;",
    "V16 qotrt_thrown;",
    "V16 *qotrt_consts = nullptr;",
    "int qotrt_nconsts = 0;",
    "long long qotrt_ticks = 0;",
    "long long qotrt_tick_limit = -1;",
    "int qotrt_max_depth = QOT_DEFAULT_MAX_DEPTH;",
    "int qotrt_cb_depth = 0;",
    "QrtFileSlot *qotrt_ftab = nullptr;",
    "int32_t qotrt_ftab_cap = 0;",
    "int32_t qotrt_ftab_free = -1;",
    "uint64_t qotrt_rand_state = 0x853C49E6748FEA9BULL;",
    "int qotrt_os_argc = 0;",
    "char **qotrt_os_argv = nullptr;",
    "QrtProcSlot *qotrt_ptab = nullptr;",
    "int32_t qotrt_ptab_cap = 0;",
    "int32_t qotrt_ptab_free = -1;",
    "QrtFfiLibSlot *qotrt_ffitab = nullptr;",
    "int32_t qotrt_ffitab_cap = 0;",
    "int32_t qotrt_ffitab_free = -1;",
    "QrtFfiSymSlot *qotrt_fsymtab = nullptr;",
    "int32_t qotrt_fsymtab_cap = 0;",
    "int32_t qotrt_fsymtab_free = -1;",
    "char qotrt_ffi_err[256];",
    "QrtSockSlot *qotrt_stab = nullptr;",
    "int32_t qotrt_stab_cap = 0;",
    "int32_t qotrt_stab_free = -1;",
    // ---- TLS 客户端（qot_tls.h）：tls_last_error 的错误缓冲单实例 ----
    "char qotrt_tls_err[256];",
    // ---- L2 原生插件----
    "QrtPlugSlot *qotrt_plugtab = nullptr;",
    "int32_t qotrt_plugtab_cap = 0;",
    "int32_t qotrt_plugtab_free = -1;",
    "QrtPlugFn *qotrt_pfn = nullptr;",
    "int32_t qotrt_pfn_cap = 0;",
    "int32_t qotrt_pfn_len = 0;",
    "int32_t qotrt_pfn_loading = -1;",
};

const char* const kRtStateDefsWin[] = {
    "LPWSTR *qotrt_os_wargv = nullptr;",
    "int qotrt_os_wargc = 0;",
};

}  // namespace

// ---------------------------------------------------------------- 单 TU

std::string cgenGenerate(const LirProgram& prog, const std::string& sourceFile,
                         const std::map<std::string, LirFunction>* fastSnaps,
                         bool dllExports, const CgenOptions& opts) {
    Cgen cg(&prog, fastSnaps, opts);
    cg.collectCalls();
    cg.planClosures();
    const auto E = [&](const std::string& s) { cg.emit(s); };
    E("// Generated by lir_cgen.py (QOT 后端 A) — DO NOT EDIT");
    E("// source: " + slashPath(sourceFile));
    E(std::string("// MODE: ") + (cg.safeMode ? "SAFE (完整运行时检查)" : "NAKED (静态可证类型裸操作)"));
    if (cg.unsafeIndex) {
        E("// CONFIG: QOT_UNSAFE_INDEX=1 —— 边界检查已按编译配置移除；"
          "越界为未定义行为，安全性由开发者自担（上帝法则）");
    }
    if (!cg.doAppend) {
        E("// CONFIG: QOT_NO_APPEND=1 —— 独占追加快路径已关闭（A/B 归因用）");
    }
    if (!cg.doIdxFuse) {
        E("// CONFIG: QOT_NO_IDXFUSE=1 —— 下标+算术融合已关闭（A/B 归因用）");
    }
    E(std::string("#include \"") + kCgenRuntimeInclude + "\"");
    E("");
    std::set<std::string> vg;
    collectVgProtos(prog, &vg);
    emitVgProtos(vg, E);
    cg.emitConsts();
    E("");
    E(fmtQotc("static V16 g[%d];", std::max(1, cg.globalUpperBound())));
    // 【可鉴符】顶层 typed 变量：原生 C++ 全局量，不占 V16 g[]。
    if (!prog.globalNativeTypes.empty()) {
        E("// AUDITED NATIVE GLOBALS");
        for (size_t k = 0; k < prog.globalNativeTypes.size(); k++) {
            NativeType t = prog.globalNativeTypes[k];
            if (t == NativeType::None || t == NativeType::Any) continue;
            E(fmtQotc("%s gq_n%d = %s;", nativeTypeCppName(t), (int)k,
                      Cgen::nativeSlotInit(t).c_str()));
        }
        E("");
    }
    // 前向声明（用户函数互调/递归；S-03 深度参数；N-04 快入口；F1 env 形参；
    // 可鉴符 typed 核心 + 动态适配器）
    for (const auto& kv : prog.funcs) {
        cg.emitFuncDecls(kv.second);
    }
    if (cg.fast) cg.fast->emitDecls(&cg.lines);
    E("");
    // F1：闭包入口表（位置纪律 = 紧随前向声明，且先于一切函数体）。
    emitCloTable(&cg, E);
    E("");
    // M4：类型表（前向声明已就位 —— 表项取方法函数地址）
    emitObjTable(&cg, E);
    E("");
    if (cg.fast) cg.fast->emitFastFuncs(&cg.lines);
    for (const auto& kv : prog.funcs) {
        cg.emitFunc(kv.second, cg.symbol(kv.second), /*isMain=*/false);
    }
    cg.emitFunc(prog.main, "qot_main", /*isMain=*/true);
    E("");
    if (dllExports) {
        emitDllExports(E);
    } else {
        emitMainEntry(E);
    }
    std::string out;
    for (size_t k = 0; k < cg.lines.size(); k++) {
        if (k) out.push_back('\n');
        out += cg.lines[k];
    }
    out.push_back('\n');
    return out;
}

// ---------------------------------------------------------------- split TU

std::shared_ptr<SplitCtx> cgenPrepareSplit(
    const LirProgram& prog, const std::string& sourceFile,
    const std::map<std::string, LirFunction>* fastSnaps,
    const std::map<std::string, std::string>* moduleOf, const CgenOptions& opts) {
    auto ctx = std::make_shared<SplitCtx>();
    ctx->prog = &prog;
    ctx->cg.reset(new Cgen(&prog, fastSnaps, opts));
    Cgen& cg = *ctx->cg;
    cg.collectCalls();
    cg.planClosures();
    if (cg.fast) cg.fast->externMode = true;
    cg.linkage = "extern";

    // ---- 归属与 TU 命名 ----
    std::map<std::string, std::string> tuNames;
    std::set<std::string> used;
    const auto tuName = [&](const std::string& mod) -> std::string {
        auto it = tuNames.find(mod);
        if (it != tuNames.end()) return it->second;
        const std::string base = cSanitizeName(mod.empty() ? std::string("m") : mod);
        std::string name = base;
        int k = 1;
        while (used.count(name) != 0 || name == "main") {
            k += 1;
            name = fmtQotc("%s_%d", base.c_str(), k);
        }
        used.insert(name);
        tuNames[mod] = name;
        return name;
    };

    for (const auto& kv : prog.funcs) {
        const LirFunction& f = kv.second;
        if (f.name.empty()) {
            ctx->fnTu[&f] = "main";  // 防御：无名函数归主 TU
            continue;
        }
        std::string mod = "main";
        if (moduleOf != nullptr) {
            auto it = moduleOf->find(f.name);
            if (it != moduleOf->end()) mod = it->second;
        }
        ctx->fnTu[&f] = tuName(mod);
    }
    ctx->sourceFile = sourceFile;
    ctx->mainTu = "main";  // 主 TU 固定名

    for (const auto& kv : prog.funcs) {
        const LirFunction& f = kv.second;
        if (!f.name.empty()) {
            auto it = ctx->fnTu.find(&f);
            ctx->fnTuByName[f.name] = (it != ctx->fnTu.end()) ? it->second : ctx->mainTu;
        }
    }

    // ---- 共享头 ----
    std::vector<std::string> saved = cg.lines;
    cg.lines.clear();
    {
        const auto E = [&](const std::string& s) { cg.emit(s); };
        E("// Generated by lir_cgen.py (QOT 后端 A · split-TU) — DO NOT EDIT");
        E(std::string("// MODE: ") + (cg.safeMode ? "SAFE (完整运行时检查)"
                                                 : "NAKED (静态可证类型裸操作)"));
        E("// 跨 TU 符号面：全局槽 / 用户函数 / N-04 快入口。");
        E("#ifndef QOT_PARTS_H_");
        E("#define QOT_PARTS_H_");
        E(std::string("#include \"") + kCgenRuntimeInclude + "\"");
        E("");
        std::set<std::string> vg;
        collectVgProtos(prog, &vg);
        emitVgProtos(vg, E);
        E(fmtQotc("extern V16 g[%d];", std::max(1, cg.globalUpperBound())));
        E("");
        for (const auto& kv : prog.funcs) {
            const LirFunction& f = kv.second;
            if (cg.fnHasEnv(f)) {
                E(fmtQotc("void %s(V16 *ret, V16 *args, int argc, int depth, QEnv *envp);",
                          cg.symbol(f).c_str()));
            } else {
                E(fmtQotc("void %s(V16 *ret, V16 *args, int argc, int depth);",
                          cg.symbol(f).c_str()));
            }
        }
        if (cg.fast) cg.fast->emitDecls(&cg.lines);
        E("");
        E("#endif");
        std::string header;
        for (size_t k = 0; k < cg.lines.size(); k++) {
            if (k) header.push_back('\n');
            header += cg.lines[k];
        }
        header.push_back('\n');
        ctx->header = header;
    }
    cg.lines = saved;

    // 模块 TU 稳定序（prog.funcs 迭代序的首次出现序；与发射次序无关）
    for (const auto& kv : prog.funcs) {
        const LirFunction& f = kv.second;
        if (f.name.empty()) continue;
        auto it = ctx->fnTu.find(&f);
        const std::string tu = (it != ctx->fnTu.end()) ? it->second : ctx->mainTu;
        if (tu != ctx->mainTu &&
            std::find(ctx->modOrder.begin(), ctx->modOrder.end(), tu) ==
                ctx->modOrder.end()) {
            ctx->modOrder.push_back(tu);
        }
    }
    return ctx;
}

namespace {

void splitEmitFastOf(SplitCtx* ctx, const std::string& tu) {
    Cgen& cg = *ctx->cg;
    if (!cg.fast) return;
    for (const auto& kv : cg.fast->forms) {
        const std::string& nm = kv.first.first;
        const int argc = kv.first.second;
        auto it = ctx->fnTuByName.find(nm);
        const std::string owner = (it != ctx->fnTuByName.end()) ? it->second : ctx->mainTu;
        if (owner == tu) cg.fast->emitOne(&cg.lines, nm, argc);
    }
}

void splitEmitFuncsOf(SplitCtx* ctx, const std::string& tu, bool isMainTu) {
    Cgen& cg = *ctx->cg;
    for (const auto& kv : ctx->prog->funcs) {
        const LirFunction& f = kv.second;
        auto it = ctx->fnTu.find(&f);
        const std::string owner = (it != ctx->fnTu.end()) ? it->second : ctx->mainTu;
        if (owner == tu) cg.emitFunc(f, cg.symbol(f), /*isMain=*/false);
    }
    if (isMainTu) {
        cg.linkage = "static";
        cg.emitFunc(ctx->prog->main, "qot_main", /*isMain=*/true);
        cg.linkage = "extern";
    }
}

}  // namespace

std::string cgenEmitSplitTu(SplitCtx* ctx, const std::string& tu, bool isMainTu) {
    Cgen& cg = *ctx->cg;
    std::vector<std::string> saved = cg.lines;
    cg.lines.clear();
    const auto E = [&](const std::string& s) { cg.emit(s); };
    if (isMainTu) {
        E("// Generated by lir_cgen.py (QOT 后端 A · split-TU) — DO NOT EDIT");
        E("// source: " + slashPath(ctx->sourceFile));
        if (cg.unsafeIndex) {
            E("// CONFIG: QOT_UNSAFE_INDEX=1 —— 边界检查已按编译配置移除；"
              "越界为未定义行为，安全性由开发者自担");
        }
        if (!cg.doAppend) {
            E("// CONFIG: QOT_NO_APPEND=1 —— 独占追加快路径已关闭（A/B 归因用）");
        }
        if (!cg.doIdxFuse) {
            E("// CONFIG: QOT_NO_IDXFUSE=1 —— 下标+算术融合已关闭（A/B 归因用）");
        }
        E("#include \"qot_parts.h\"");
        E("");
        // P0：运行时状态由预编译 libqotrt_cpp.a 单点定义；生成 TU 不再重复定义。
        (void)kRtStateDefs;
#if defined(_WIN32)
        (void)kRtStateDefsWin;
#endif
        E("");
        E(fmtQotc("V16 g[%d];", std::max(1, cg.globalUpperBound())));
        E("");
        cg.emitConsts();
        E("");
        emitCloTable(&cg, E);
        E("");
        // M4：类型表（主 TU 单点定义；qot_parts.h 的函数 extern 声明已覆盖方法符号）
        emitObjTable(&cg, E);
        E("");
        splitEmitFastOf(ctx, ctx->mainTu);
        splitEmitFuncsOf(ctx, ctx->mainTu, /*isMainTu=*/true);
        E("");
        emitMainEntry(E);
    } else {
        E("// Generated by lir_cgen.py (QOT 后端 A · split-TU) — DO NOT EDIT");
        E("// module TU: " + tu);
        E("#include \"qot_parts.h\"");
        E("");
        splitEmitFastOf(ctx, tu);
        splitEmitFuncsOf(ctx, tu, /*isMainTu=*/false);
    }
    std::string out;
    for (size_t k = 0; k < cg.lines.size(); k++) {
        if (k) out.push_back('\n');
        out += cg.lines[k];
    }
    out.push_back('\n');
    cg.lines = saved;
    return out;
}

SplitBundle cgenGenerateSplit(const LirProgram& prog, const std::string& sourceFile,
                              const std::map<std::string, LirFunction>* fastSnaps,
                              const std::map<std::string, std::string>* moduleOf,
                              const CgenOptions& opts) {
    auto ctx = cgenPrepareSplit(prog, sourceFile, fastSnaps, moduleOf, opts);
    SplitBundle bundle;
    bundle.header = ctx->header;
    bundle.main = cgenEmitSplitTu(ctx.get(), ctx->mainTu, /*isMainTu=*/true);
    for (const std::string& tu : ctx->modOrder) {
        std::string src = cgenEmitSplitTu(ctx.get(), tu, /*isMainTu=*/false);
        bool blank = true;
        for (char ch : src) {
            if (ch != ' ' && ch != '\t' && ch != '\n' && ch != '\r' && ch != '\f' &&
                ch != '\v') {
                blank = false;
                break;
            }
        }
        if (!blank) bundle.tus.emplace_back(tu, src);
    }
    for (const auto& kv : prog.funcs) {
        const LirFunction& f = kv.second;
        if (f.name.empty()) continue;
        auto it = ctx->fnTu.find(&f);
        bundle.moduleMap.emplace_back(
            f.name, (it != ctx->fnTu.end()) ? it->second : ctx->mainTu);
    }
    return bundle;
}

}  // namespace qotc
