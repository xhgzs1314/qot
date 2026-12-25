// QOT-MIR 操作子编码（Bin/Un/Cast 的操作数，与既有语义子码同号）。
#pragma once

#include <cstdint>

namespace qotc {

// Bin 子码：1..14 与既有 LIR LOP_* / 字节码 BINARY_OP 完全一致
// （动态域直接透传给 qotrt_arith；标量域由 QOT-Ty 选择原生运算）。
enum MirBinOp : int32_t {
    MB_ADD = 1,
    MB_SUB = 2,
    MB_MUL = 3,
    MB_DIV = 4,
    MB_MOD = 5,
    MB_POW = 6,
    MB_GT = 7,
    MB_LT = 8,
    MB_GE = 9,
    MB_LE = 10,
    MB_EQ = 11,
    MB_NE = 12,
    MB_AND = 13,
    MB_OR = 14,
    // 位运算（语法糖 `& | ^^ << >>` 解析期已脱糖成 bit_* 调用；
    // 后续 lowering 可直接用这些编码，不必再绕内建）。
    MB_BITAND = 20,
    MB_BITOR = 21,
    MB_BITXOR = 22,
    MB_SHL = 23,
    MB_SHR = 24,
    MB_IDIV = 25,  // 标量整数除法（int_div，checked divzero）
    MB_IMOD = 26,  // 标量整数取模（int_mod，checked divzero）
};

enum MirUnOp : int32_t {
    MU_NEG = 1,     // 一元负号
    MU_NOT = 2,     // 逻辑非
    MU_BITNOT = 3,  // 按位取反（~）
};

// Cast 种类：显式边界（any<->typed 与安全扩宽/显式窄化）。
enum MirCast : int32_t {
    MC_NONE = 0,
    // 标量之间（安全扩宽）
    MC_I32_TO_I64 = 1,
    MC_U32_TO_I64 = 2,
    MC_U32_TO_U64 = 3,
    MC_F32_TO_F64 = 4,
    // 显式数值转换
    MC_I64_TO_F64 = 5,
    MC_I32_TO_F64 = 6,
    MC_U32_TO_F64 = 7,
    MC_U64_TO_F64 = 8,
    MC_F64_TO_I64 = 9,
    MC_F64_TO_I32 = 10,
    MC_I32_TO_F32 = 26,
    MC_I64_TO_I32 = 11,
    MC_I32_TO_U32 = 12,
    MC_I64_TO_U64 = 13,
    MC_U64_TO_I64 = 14,
    MC_F64_TO_F32 = 15,
    MC_BOOL_TO_I64 = 16,
    MC_I64_TO_BOOL = 17,
    MC_I64_TO_U32 = 18,
    MC_I64_TO_F32 = 19,
    // any -> typed（带运行时检查）
    MC_ANY_TO_I64 = 20,
    MC_ANY_TO_I32 = 21,
    MC_ANY_TO_U64 = 22,
    MC_ANY_TO_F64 = 23,
    MC_ANY_TO_F32 = 24,
    MC_ANY_TO_BOOL = 25,
    // typed -> any（装箱）
    MC_I64_TO_ANY = 30,
    MC_I32_TO_ANY = 31,
    MC_U64_TO_ANY = 32,
    MC_U32_TO_ANY = 33,
    MC_F64_TO_ANY = 34,
    MC_F32_TO_ANY = 35,
    MC_BOOL_TO_ANY = 36,
    MC_ANY_TO_ANY = 37,
};

}  // namespace qotc
