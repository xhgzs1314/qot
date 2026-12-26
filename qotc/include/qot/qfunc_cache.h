// 函数级磁盘缓存（设计 §7.3 第二级：qmodFuncKey(func_mir_hash, dep_interface_hash)）。
// 缓存内容为单个函数经 MIR→QBE IL→QBE 编译后的目标汇编片段，
// 因此命中时可跳过该函数的全部 pass、QBE 下降与 QBE 编译，并立即释放其 MIR IR。
#pragma once

#include <cstdint>
#include <string>

namespace qotc {

class MirModule;
struct FuncDecl;

// 计算函数 MIR 内容哈希（含函数签名、Body、所属模块全局上下文、目标与编译开关）。
uint64_t qfuncMirHash(const MirModule& mod, const FuncDecl& fd, uint32_t fid,
                      const std::string& target, uint64_t depIfaceHash, uint32_t flags);

// 两级缓存键：qmodFuncKey(mir_hash, dep_interface_hash)。
uint64_t qfuncCacheKey(uint64_t func_mir_hash, uint64_t dep_interface_hash);

// 读取/写入函数级汇编片段缓存；任何校验失败按未命中处理（不中止编译）。
bool qfuncCacheLoad(uint64_t key, std::string& asmText);
bool qfuncCacheStore(uint64_t key, const std::string& asmText);

}  // namespace qotc
