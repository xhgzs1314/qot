// `qotc run <源.qot>` 的 CLI 驱动：默认入口已切到 QOT-MIR 直译器
// （AST→MIR→passes→mir_interp，与 QBE AOT 同一份 MIR 语义）。
#include <cstdio>
#include <memory>
#include <string>

#include "qot/mir_driver.h"
#include "qotc/interp.h"
#include "qotc/lir.h"

int runSource(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr,
                     "用法: qotc run <源.qot> [--no-ownership] [--no-color]\n"
                     "  （默认走 QOT-MIR 直译器；--stage/--opt/--inline 为旧管线兼容选项，忽略）\n");
        return 2;
    }
    const std::string in = argv[2];
    bool ownership = true;
    bool color = true;
    for (int k = 3; k < argc; k++) {
        const std::string a(argv[k]);
        if (a == "--ownership") {
            ownership = true;
        } else if (a == "--no-ownership") {
            ownership = false;
        } else if (a == "--no-color") {
            color = false;
        } else if (a == "--opt" || a == "--inline" ||
                   a.rfind("--stage=", 0) == 0) {
            // 旧管线兼容选项：新默认入口无这些分档，忽略。
        } else if (a == "-h" || a == "--help") {
            std::printf("用法: qotc run <源.qot> [--no-ownership] [--no-color]\n");
            return 0;
        } else {
            std::fprintf(stderr, "qotc run: 未知选项 %s\n", a.c_str());
            return 2;
        }
    }
    return qotc::mirRunFile(in, ownership, color);
}
