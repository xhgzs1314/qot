// QOT-MIR 二进制模块接口（.qmod，设计 §7.1 / §7.3）。
//   * require 只读 .qmod 二进制，不解析模块源码、不做文本拼接；
//   * 符号带 mangle(module_id, name)，杜绝 mod##name 裸名碰撞；
//   * 两级内容哈希缓存：模块级（源码哈希 + 依赖接口哈希 + 编译器指纹 + flags）
//     与函数级（函数 MIR 哈希 + 依赖接口哈希，见 QmodStore::funcKey）。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "qotc/ast.h"

namespace qotc {

struct QmodError {
    std::string message;
};

// 路径解析（与旧 Inliner::resolveQotPath 同律，复用给 .qmod 缓存键）。
std::string qmodResolvePath(const std::string& rawName, const std::string& currentFile);

// 64 位 FNV-1a 内容哈希（确定性、跨进程稳定；用于缓存键与 module_id）。
uint64_t qmodHashBytes(const void* data, size_t len);
uint64_t qmodHashString(const std::string& s);

// AST 二进制序列化/反序列化（节点池/列表池/字符串池，无源码文本）。
std::vector<uint8_t> qmodSerializeAst(const Ast& ast, uint32_t root);
bool qmodDeserializeAst(const std::vector<uint8_t>& bytes, Ast& out, uint32_t* root,
                        QmodError* err);

// 单一 .qmod 文件：HEADER + DEPS + INTERFACE + AST。
struct QmodData {
    uint32_t format_ver = 1;
    uint32_t compiler_fingerprint = 0;
    uint64_t module_id = 0;
    uint64_t source_hash = 0;
    uint64_t interface_hash = 0;
    std::vector<uint64_t> dep_hashes;
    std::vector<std::string> exports;      // 顶层函数/变量原名
    std::vector<std::string> mangled_syms; // 与 exports 一一对应
    std::vector<uint8_t> ast_bytes;
    uint32_t ast_root = 0;
};

bool qmodWrite(const std::string& path, const QmodData& data, QmodError* err);
bool qmodRead(const std::string& path, QmodData* data, QmodError* err);

// 缓存根目录：<QOT_CACHE_DIR 或 ~/.qot/cache>/qotc/v2
std::string qmodCacheRoot();

// 模块级缓存键（两级哈希的第一级）。
std::string qmodModuleKey(const std::string& source_hash_hex,
                          const std::vector<uint64_t>& dep_hashes,
                          uint32_t compiler_fingerprint);

// 函数级缓存键（两级哈希的第二级：函数 MIR 哈希 + 依赖接口哈希）。
uint64_t qmodFuncKey(uint64_t func_mir_hash, uint64_t dep_interface_hash);

// 当前编译单元已加载的所有 .qmod 依赖接口哈希的确定性聚合（供函数级缓存键使用）。
uint64_t qmodDepInterfaceHash();

// 把 require 链上的 .qmod 合并进主 AST（递归、带环检测、符号 mangle、
// 移除 RequireStatement 节点）。成功后 root 指向合并后的 Start 节点。
bool qmodLoadAndMerge(const std::string& mainPath, Ast& ast, uint32_t* root, QmodError* err);

}  // namespace qotc
