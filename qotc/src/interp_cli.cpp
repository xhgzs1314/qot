// `qotc run <源.qot>` 的 CLI 驱动（独立 TU：避开 windows.h 的 VARENUM
// 与 runtime 的 VT_NULL/VT_BOOL/VT_INT 全局枚举名冲突）。
#include <memory>
#include <string>

#include "qotc/interp.h"
#include "qotc/lir.h"

// 在 cli_main.cpp 定义（匿名命名空间里的 emitLir 的非 static 桥，复用唯一前端）
int s4EmitLir(const std::string &in, const std::string &out, bool opt, bool inlineMode,
              bool color, const std::string &stage, bool binary, bool noOut,
              std::shared_ptr<qotc::LirProgram> *outProg);

int runSource(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr,
                     "用法: qotc run <源.qot> [--stage=auto|lower|inline|promote|f64|"
                     "peeph|unbox|passes|ssa] [--inline] [--opt] [--no-color]\n");
        return 2;
    }
    const std::string in = argv[2];
    bool opt = false, color = true;
    // 【S4-PERF】默认档 = auto：生产全链优化 + 递归函数回滚。逐档对照见
    // cli_main.emitLir 的 stage=="auto" 分支注释；--stage=lower 仍是「裸
    // lower 产物」的原口径，用于 A/B 归因。
    std::string stage = "auto";
    for (int k = 3; k < argc; k++) {
        const std::string a(argv[k]);
        // --inline 恒开（下方注释），保留该开关只为 CLI 兼容旧脚本。
        if (a == "--inline") continue;
        else if (a == "--opt") opt = true;
        else if (a == "--no-color") color = false;
        else if (a.rfind("--stage=", 0) == 0) stage = a.substr(8);
        else {
            std::fprintf(stderr, "qotc run: 未知选项 %s\n", a.c_str());
            return 2;
        }
    }
    // 只跑前端 + lower，不落盘、不调 g++、不反序列化 —— 语义前端仍只有一条。
    std::shared_ptr<qotc::LirProgram> prog;
    // 恒开 --inline：无 require 的程序是恒等变换，有 require 的必须内联
    // （直译器当前不实现 LIR 的 REQUIRE/CALL_MODULE 运行期加载）。
    const int rc = s4EmitLir(in, /*out=*/"", opt, /*inlineMode=*/true,
                             color, stage, /*binary=*/false, /*noOut=*/true, &prog);
    if (rc != 0) return rc;
    if (!prog) {
        std::fprintf(stderr, "qotc run: 前端未产出 LIR\n");
        return 1;
    }
    return qotc::runInterp(*prog, 0, nullptr);
}
