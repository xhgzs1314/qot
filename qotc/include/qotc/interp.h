// S4 · C++ 直译器（direct-threaded interpreter over LIR）
//
// 设计纪律（大道至简）：
//   * 语义只在 runtime（qot_aot_runtime.h / qotrt.lib）；本文件只有调度。
//   * 与 AOT 共用同一份前端（qotc 的 lexer/parser/sema/lower）。
//   * 内建分派表由 builtins.toml（经 builtins_gen.cpp）生成，零手工维护。
//   * 当前覆盖 v1 LIR 的直线/分支/调用/容器子集；闭包/try/对象/GUI 待 S4 剩余轮次。
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "qot_aot_runtime.h"
#include "qotc/lir.h"

namespace qotc {

using BuiltinFn = V16 (*)(V16 *, int);

struct BuiltinEntry {
    const char *name;
    BuiltinFn fn;
};

extern const BuiltinEntry kBuiltinDispatch[];
extern const int kBuiltinDispatchCount;

// 在进程内直接执行 LIR（不落盘、不调 g++）。返回进程退出码。
int runInterp(const LirProgram &prog, int argc = 0, char **argv = nullptr);

// 内建名 → 函数指针（分派表线性扫描；启动期可缓存）
BuiltinFn findBuiltin(const std::string &name);

// args_get 的 S4 口径：与 AOT exe「无脚本参数」同形（固定空数组）
V16 s4ArgsGet();

}  // namespace qotc
