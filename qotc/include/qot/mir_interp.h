// MIR 直译器：逐条执行 QOT-MIR Body（与 AOT 同源，执行同一份 MIR 指令，
// 含所有权指令；不存在“只解释快速路径”的剥离）。
#pragma once

#include <string>

#include "qot/mir_module.h"
#include "qot/mir_ops.h"
#include "qot/mir_rt.h"

namespace qotc {

struct MirInterpOptions {
    uint32_t max_depth = 5000;  // 与运行时 QOT_DEFAULT_MAX_DEPTH 同口径
    uint64_t max_steps = 200000000ull;  // 死循环护栏（超限报运行时错误）
};

struct MirInterpResult {
    bool ok = true;
    std::string error;
    int exit_code = 0;
    int err_code = 2000;  // 与错误契约一致：运行时错误 [2000]
};

// 运行模块入口函数（entry，无参数）。返回值由入口函数 local 0 决定（忽略）。
MirInterpResult mirInterpRun(MirModule& module, FuncId entry,
                             const MirInterpOptions& opts = {});

}  // namespace qotc
