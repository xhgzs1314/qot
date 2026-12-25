// 新管线 CLI 入口：AST → QOT-MIR → （ty_lattice/ownership）→ 直译器 / QBE → exe。
// Round 2 以独立子命令显式接入（mirrun / mirbuild / --emit=mir|qbe）；旧管线在
// 语言覆盖补齐前仍保留为既有 run/build 路径。
#pragma once

#include <string>

namespace qotc {

int mirRunFile(const std::string& in, bool ownership, bool color);
int mirBuildFile(const std::string& in, const std::string& out, bool ownership, bool color,
                 const std::string& keepAsmPath = std::string());
int mirEmitFile(const std::string& in, const std::string& what, const std::string& out,
                bool ownership, bool color);

// `qotc mirrun <file> [--ownership]` / `qotc mirbuild <file> -o out.exe [--ownership]`
int runMirCli(int argc, char** argv);

}  // namespace qotc
