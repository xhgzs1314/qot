// 新管线（默认入口）：AST → QOT-MIR → （ty_lattice/ownership）→ 直译器 / QBE → exe。
#pragma once

#include <string>

namespace qotc {

int mirRunFile(const std::string& in, bool ownership, bool color);
int mirBuildFile(const std::string& in, const std::string& out, bool ownership, bool color,
                 const std::string& keepAsmPath = std::string(), bool stats = false);
int mirEmitFile(const std::string& in, const std::string& what, const std::string& out,
                bool ownership, bool color);

// `qotc mirrun <file> [--ownership]` / `qotc mirbuild <file> -o out.exe [--ownership]`
// （默认 `qotc run/build` 已走同一管线；这两个子命令保留为显式别名。）
int runMirCli(int argc, char** argv);

}  // namespace qotc
