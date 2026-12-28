// 静态「动态域非堆」分类（第 10 轮）：ownership_elaborate 与 verify_body 共用的
// 同一条 must-analysis（同一份实现，按构造保证两侧结论一致）。
//
// 级别（只对动态域 Any/Top 局部有意义）：
//   0 = MaybeHeap：可能持有堆对象（含未知/未定），需要所有权指令
//   1 = NonHeap  ：所有定义点都是标量 V16 tag ∈ {NONE,NULL,BOOL,NUM,INT}
//   2 = NumLike  ：所有定义点 tag ∈ {NUM,INT}（qotrt_is_num_tag 严格集合）
//
// 语义契约：被分类为 >=1 的局部在运行期任何时刻都不会持有堆对象，因此
// Retain/Release/Drop/Trace 对它恒为 no-op，所有权展开可跳过；verify 独立重算
// 同一分类来校验资源守恒（并对该类局部出现所有权指令直接报错）。
//
// 分类只依赖 MIR 定义点与（可选的）FuncDecl 内建元数据，不使用任何运行期调用，
// 因此 mir_core 等不链接运行时的单测也能构造同一结论；module==nullptr 时对
// Call 结果一律保守取 0。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "qot/mir.h"
#include "qot/mir_module.h"
#include "qot/mir_ops.h"
#include "qot/mir_rt.h"

namespace qotc {

namespace nonheap_detail {

enum : uint8_t {
    NH_MAYBE_HEAP = 0,
    NH_NON_HEAP = 1,
    NH_NUM_LIKE = 2,
    NH_TOP = 3,  // 数据流 TOP：尚无定义（不构成约束）
};

inline uint8_t nhMin(uint8_t a, uint8_t b) { return a < b ? a : b; }

inline bool nhIsDynamic(Ty t) { return t && (t->kind == TyKind::Any || t->kind == TyKind::Top); }

// 非 ~ 1/2 的 Bin 子码：从 NumLike 定义点传播到调用者可见的级别。
inline uint8_t nhBinLevel(int32_t op, uint8_t al, uint8_t bl) {
    if (op == MB_AND || op == MB_OR) return NH_NON_HEAP;  // bool 或 null，恒非堆
    if (op >= MB_ADD && op <= MB_NE) {
        if (al == NH_NUM_LIKE && bl == NH_NUM_LIKE) return NH_NUM_LIKE;
        if (op == MB_ADD) return NH_MAYBE_HEAP;  // 含 null/bool/串拼接分支
        // op 2..12 且两侧都 NonHeap 但非双 NumLike：拆箱路径落 null / bool
        if ((al == NH_NON_HEAP || al == NH_NUM_LIKE) &&
            (bl == NH_NON_HEAP || bl == NH_NUM_LIKE))
            return NH_NON_HEAP;
        return NH_MAYBE_HEAP;
    }
    return NH_MAYBE_HEAP;
}

inline uint8_t nhUnLevel(int32_t op, uint8_t al) {
    if (op == MU_NOT) return NH_NON_HEAP;  // qotrt_bool(...) 恒 BOOL
    if (op == MU_NEG) return al == NH_NUM_LIKE ? NH_NUM_LIKE : NH_NON_HEAP;
    return NH_NON_HEAP;  // 其余一元（含 bitnot）动态域落 null
}

// 标量→动态域的带值转换级别（MC_*_TO_ANY）。
inline uint8_t nhCastScalarToAny(int32_t kind) {
    switch (kind) {
        case MC_I64_TO_ANY:
        case MC_I32_TO_ANY:
        case MC_U64_TO_ANY:
        case MC_U32_TO_ANY:
        case MC_F64_TO_ANY:
        case MC_F32_TO_ANY:
            return NH_NUM_LIKE;
        case MC_BOOL_TO_ANY:
            return NH_NON_HEAP;
        default:
            return NH_MAYBE_HEAP;
    }
}

// 内建 Call 返回值的级别（未知一律 0 保守）。
inline uint8_t nhBuiltinLevel(const FuncDecl& fd) {
    if (!fd.is_builtin) return NH_MAYBE_HEAP;
    const int bi = fd.builtin_id;
    if (bi == QMIR_BI_BY_NAME) {
        // 仅在 builtins.toml/qotrt 实现可证恒返回标量（INT/NUM/BOOL）时白名单。
        static const char* kWhitelist[] = {
            "builtin:str_len", "builtin:str_byte_at", "builtin:arr_push", "builtin:glen",
        };
        for (const char* w : kWhitelist)
            if (fd.name == w) return NH_NUM_LIKE;
        return NH_MAYBE_HEAP;
    }
    switch (bi) {
        case QMIR_BI_INT_DIV:
        case QMIR_BI_INT_MOD:
        case QMIR_BI_GLEN:
        case QMIR_BI_LEN:
        case QMIR_BI_STR_TO_NUM:
        case QMIR_BI_BIT_AND:
        case QMIR_BI_BIT_OR:
        case QMIR_BI_BIT_XOR:
        case QMIR_BI_BIT_SHL:
        case QMIR_BI_BIT_SHR:
            return NH_NUM_LIKE;
        case QMIR_BI_BIT_NOT:
            return NH_NUM_LIKE;
        case QMIR_BI_IS_NUMBER:
        case QMIR_BI_PUSH:
        case QMIR_BI_LOGIC_OP:
        case QMIR_BI_NONE_VAL:
            return NH_NON_HEAP;
        default:
            return NH_MAYBE_HEAP;
    }
}

}  // namespace nonheap_detail

// 返回 size == body.locals.len() 的级别数组（0/1/2，见文件头）。
inline std::vector<uint8_t> classify_dynamic_nonheap(const Body& body,
                                                    const MirModule* module) {
    using namespace nonheap_detail;
    const uint32_t nblk = body.blocks.len();
    const uint32_t nloc = body.locals.len();
    std::vector<uint8_t> defLevel(nloc, NH_TOP);
    if (nblk == 0 || nloc == 0) {
        for (auto& v : defLevel)
            if (v > NH_NUM_LIKE) v = NH_MAYBE_HEAP;
        return defLevel;
    }
    std::vector<uint8_t> isDyn(nloc, 0);
    for (uint32_t i = 0; i < nloc; ++i)
        isDyn[i] = nhIsDynamic(body.locals[LocalId(i)].ty) ? 1 : 0;

    auto calleeOf = [&](FuncId id) -> const FuncDecl* {
        if (!module || !id.valid() || id.index() >= module->count()) return nullptr;
        return &module->func(id);
    };
    // 读取 place 的当前级别（TOP/越界 → 0 保守）。
    auto placeLevel = [&](Place p, const std::vector<uint8_t>& st) -> uint8_t {
        if (!p.valid() || p.has_projections() || p.local.index() >= nloc) return NH_MAYBE_HEAP;
        const uint32_t li = p.local.index();
        if (!isDyn[li]) return NH_MAYBE_HEAP;
        const uint8_t v = st[li];
        return v >= NH_TOP ? NH_MAYBE_HEAP : v;
    };

    auto rvLevel = [&](const Statement& s, const std::vector<uint8_t>& st) -> uint8_t {
        const Rvalue& rv = s.rvalue;
        switch (rv.op) {
            case Op::Copy:
            case Op::Move:
                return placeLevel(rv.a, st);
            case Op::Const: {
                if (!rv.constant.valid() || rv.constant.index() >= body.consts.len())
                    return NH_MAYBE_HEAP;
                const ConstValue& c = body.consts[rv.constant];
                switch (c.kind) {
                    case ConstKind::Int:
                    case ConstKind::Float:
                        return NH_NUM_LIKE;
                    case ConstKind::Bool:
                    case ConstKind::None:
                        return NH_NON_HEAP;
                    default:
                        return NH_MAYBE_HEAP;  // Str
                }
            }
            case Op::Bin: {
                if (!rv.a.valid() || !rv.b.valid()) return NH_MAYBE_HEAP;
                if (!isDyn[rv.a.local.index()] || !isDyn[rv.b.local.index()])
                    return NH_MAYBE_HEAP;
                return nhBinLevel(rv.bin_op, placeLevel(rv.a, st), placeLevel(rv.b, st));
            }
            case Op::Un: {
                if (!rv.a.valid() || rv.a.local.index() >= nloc) return NH_MAYBE_HEAP;
                const uint8_t al = placeLevel(rv.a, st);
                return nhUnLevel(rv.un_op, al);
            }
            case Op::Cast: {
                if (rv.un_op == MC_ANY_TO_ANY) return placeLevel(rv.a, st);
                return nhCastScalarToAny(rv.un_op);
            }
            case Op::Guard:
                return NH_NUM_LIKE;  // qotmir_guard_tag 返回 int 0/1
            default:
                return NH_MAYBE_HEAP;  // Aggregate / Thrown / 其它
        }
    };

    auto callLevel = [&](const Terminator& t) -> uint8_t {
        const FuncDecl* fd = calleeOf(t.callee);
        if (!fd) return NH_MAYBE_HEAP;
        return nhBuiltinLevel(*fd);
    };

    // 前向 must 数据流：in[entry][dyn arg] = 0，其余 = TOP；状态单调下降。
    std::vector<std::vector<uint8_t>> in(nblk, std::vector<uint8_t>(nloc, NH_TOP));
    std::vector<uint8_t> inQueue(nblk, 0), reached(nblk, 0);
    std::vector<uint32_t> work;
    auto pushBlock = [&](uint32_t b) {
        if (b >= nblk || inQueue[b]) return;
        inQueue[b] = 1;
        work.push_back(b);
    };
    for (uint32_t li = 1; li <= body.arg_count && li < nloc; ++li) {
        if (isDyn[li]) in[0][li] = NH_MAYBE_HEAP;
    }
    reached[0] = 1;
    pushBlock(0);
    while (!work.empty()) {
        const uint32_t bi = work.back();
        work.pop_back();
        inQueue[bi] = 0;
        std::vector<uint8_t> st = in[bi];
        const BlockData& blk = body.blocks[BlockId(bi)];
        // 语句
        for (const Statement& s : blk.statements) {
            if (s.op != Op::Assign) {
                // 其余语句只允许无定义的所有权/控制流标记；未知定义按 0 保守处理。
                switch (s.op) {
                    case Op::Nop:
                    case Op::ArenaPush:
                    case Op::ArenaReset:
                    case Op::TryLeave:
                    case Op::Retain:
                    case Op::Release:
                    case Op::Drop:
                    case Op::Trace:
                        continue;
                    default:
                        break;
                }
                ops_for_each_def(s, body, [&](Place p) {
                    if (!p.valid() || p.local.index() >= nloc) return;
                    const uint32_t d = p.local.index();
                    if (!isDyn[d]) return;
                    if (defLevel[d] > NH_MAYBE_HEAP) defLevel[d] = NH_MAYBE_HEAP;
                    if (st[d] > NH_MAYBE_HEAP) st[d] = NH_MAYBE_HEAP;
                });
                continue;
            }
            if (!s.place.valid() || s.place.local.index() >= nloc) continue;
            const uint32_t d = s.place.local.index();
            if (!isDyn[d]) continue;
            const uint8_t lvl = rvLevel(s, st);
            if (lvl < defLevel[d]) defLevel[d] = lvl;
            if (lvl < st[d]) st[d] = lvl;
        }
        // 终结符 Call 定义 dst
        const Terminator& t = blk.terminator;
        if (t.op == Op::Call && t.place.valid() && t.place.local.index() < nloc) {
            const uint32_t d = t.place.local.index();
            if (isDyn[d]) {
                const uint8_t lvl = callLevel(t);
                if (lvl < defLevel[d]) defLevel[d] = lvl;
                if (lvl < st[d]) st[d] = lvl;
            }
        }
        // 传播到所有后继（含 unwind）
        ops_for_each_successor(t, body, [&](BlockId succ, EdgeKind) {
            if (!succ.valid() || succ.index() >= nblk) return;
            const uint32_t si = succ.index();
            std::vector<uint8_t>& dst = in[si];
            if (!reached[si]) {
                reached[si] = 1;
                dst = st;
                pushBlock(si);
                return;
            }
            bool changed = false;
            for (uint32_t li = 0; li < nloc; ++li) {
                if (!isDyn[li]) continue;
                const uint8_t nv = nhMin(dst[li], st[li]);
                if (nv != dst[li]) {
                    dst[li] = nv;
                    changed = true;
                }
            }
            if (changed) pushBlock(si);
        });
    }
    std::vector<uint8_t> out(nloc, NH_MAYBE_HEAP);
    for (uint32_t li = 0; li < nloc; ++li) {
        if (!isDyn[li]) continue;
        const uint8_t v = defLevel[li];
        out[li] = (v == NH_NUM_LIKE || v == NH_NON_HEAP) ? v : NH_MAYBE_HEAP;
    }
    return out;
}

}  // namespace qotc
