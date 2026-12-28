// ============================================================================
// QOT 统一错误契约（单一真源）
//
// 本头是以下三类数值的**唯一定义处**：
//   * 错误码（code）—— 与 error_system.py ErrorCode 数值对齐；
//   * 进程退出码（exit）—— 分区，且**避开 GNU timeout(1) 的 124**；
//   * 资源上限默认值（深度）—— QOT_MAX_DEPTH 环境变量可覆盖。
//
// 引用者：
//   * qot_aot_runtime.h（AOT 产物 + S4 直译器共用同一份语义）；
//   * qotc/include/qotc/common.h（前端诊断）；
//   * qotc/src/cgen_out.cpp（生成代码里的运行时状态定义）。
//
// 变更纪律：任何数值改动必须同步 testing/unit/test_error_contract.py 的钉子，
// 以及 testing/cases/*/*.json 里引用退出码的用例。禁止再出现裸字面量。
// ============================================================================
#pragma once

// ---- 错误码（与 error_system.ErrorCode 对齐；数值冻结）--------------------
#define QOT_ERR_SYNTAX            1000  // 语法错误
#define QOT_ERR_LEX               2000  // 词法错误（parser 包装，历史沿用 2000）
#define QOT_ERR_RUNTIME           2000  // 通用运行期错误（超时 / 深度超限）
#define QOT_ERR_UNCAUGHT          2001  // 未捕获 throw（C++ 侧语义；Python 前端已退役）
#define QOT_ERR_TYPE_MISMATCH     2002
#define QOT_ERR_NOT_CALLABLE      2013
#define QOT_ERR_IO                3000  // 通用 I/O
#define QOT_ERR_FILE_NOT_FOUND    3001
#define QOT_ERR_COMPILE           4000
#define QOT_ERR_COMPILE_TYPE      4001
#define QOT_ERR_QTC               4005
#define QOT_ERR_SYSTEM            9000  // 直译器内部故障（slot/未知 op 等）

// ---- 退出码分区 ------------------------------------------------------------
// 0 正常 / 1 用法或参数错 / 2 编译期错 / 3 运行期错 / 4 未捕获异常 /
// 5 执行超时。**没有一个等于 124**：124 是 GNU timeout(1) 的专用码，
// 程序自身绝不使用，调用方可据此区分「被外部超时杀掉」与「程序报错退出」。
#define QOT_EXIT_OK               0
#define QOT_EXIT_USAGE            1
#define QOT_EXIT_COMPILE          2
#define QOT_EXIT_RUNTIME          3
#define QOT_EXIT_UNCAUGHT         4
#define QOT_EXIT_TIMEOUT          5

// ---- 资源上限默认值 --------------------------------------------------------
// 递归深度上限：三条执行路径（直译器 / C 后端 / x64 后端）共用同一默认值。
// QOT_MAX_DEPTH 正整数可覆盖（qotrt_init_limits 统一读取）。
#define QOT_DEFAULT_MAX_DEPTH     5000
