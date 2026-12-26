// MIR → QBE IL 唯一下降（由 ops.def 的 LowerHook 穷尽分派）与 QBE 编译封装。
// QBE 只承担机器层：SSA/GVN/GCM/指令选择/寄存器分配/发射，不认识 QOT 语义。
#pragma once

#include <string>

#include "qot/mir_module.h"

namespace qotc {

struct QbeLowerResult {
    bool ok = false;
    std::string il;  // 生成的 QBE IL 文本
    std::string error;
};

// 把模块里所有用户函数 + main 包装降成 QBE IL。entry 是 qot_main 的 FuncId。
QbeLowerResult mirToQbeIl(const MirModule& module, FuncId entry);

// 单函数独立 QBE IL 片段（含其专属字符串 data 定义），供函数级并发编译与磁盘缓存。
bool qbeLowerFunctionFragment(const MirModule& module, const FuncDecl& fd,
                              std::string& outIl, std::string& err);

// 全局表 + 包装 + main 包装（不含用户函数体），供并发编译后拼装。
bool qbeLowerGlobals(const MirModule& module, FuncId entry,
                     std::string& outIl, std::string& err);

struct QbeCompileResult {
    bool ok = false;
    std::string asm_text;
    std::string error;
};

// 调用内嵌 QBE 库（qbe_lib.h）把 IL 编译成目标汇编。
// 调用约定/unwind 元数据由 QBE amd64 发射器按 target 分派：
//   amd64_win  → Win64 ABI（SEH .seh_proc + XMM6-14 保存）
//   amd64_sysv → System V ABI（DWARF CFI .eh_frame）
QbeCompileResult qbeCompileIl(const std::string& il, const std::string& target);

// 平台唯一真相：Windows = amd64_win；Linux/POSIX = amd64_sysv。
const char* qbeNativeTarget();

}  // namespace qotc
