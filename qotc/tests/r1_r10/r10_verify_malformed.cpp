// R10 最小复现：verify_body 必须拒绝畸形 MIR（非法跳转目标 / 未持有资源被 Release）。
#include <cstdio>
#include <string>

#include "qot/mir.h"
#include "qot/mir_module.h"
#include "qot/mir_ops.h"
#include "qot/pass_core.h"
#include "qot/ty.h"
#include "qot/verify.h"

using namespace qotc;

static int fails = 0;
static void check(bool cond, const char* what) {
    if (!cond) {
        ++fails;
        std::printf("FAIL R10: %s\n", what);
    }
}

static LocalId addLocal(Body& b, Ty ty, bool arg = false) {
    LocalDecl d;
    d.ty = ty;
    d.is_arg = arg;
    return b.locals.push(d);
}

static BlockId addBlock(Body& b) {
    BlockId id = b.blocks.push(BlockData{});
    b.preds.emplace_back();
    return id;
}

int main() {
    TyInterner tys;
    {
        Body b;
        b.func = FuncId(0);
        addBlock(b);
        Terminator g;
        g.op = Op::Goto;
        g.target = BlockId(99);
        b.blocks[Body::entry()].terminator = g;
        rebuild_preds(b);
        VerifyResult r = verify_body(b, "r10_bad_target", MirPhase::PreOwnership, nullptr, {&tys});
        check(!r.ok(), "verify_body rejects out-of-range Goto target");
        check(!r.errors.empty() && !r.errors[0].message.empty(), "verify_body 给出错误诊断");
    }
    {
        Body b;
        b.func = FuncId(0);
        addBlock(b);
        LocalId l0 = addLocal(b, tys.any(), true);
        (void)l0;
        LocalId l1 = addLocal(b, tys.any());
        Statement s;
        s.op = Op::Release;
        s.place = Place::of(l1);
        b.blocks[Body::entry()].statements.push_back(s);
        Terminator ret;
        ret.op = Op::Return;
        b.blocks[Body::entry()].terminator = ret;
        rebuild_preds(b);
        VerifyResult r = verify_body(b, "r10_bad_release", MirPhase::PreOwnership, nullptr, {&tys});
        check(!r.ok(), "verify_body rejects Release on non-owned local");
        check(!r.errors.empty() && !r.errors[0].message.empty(), "invalid Release has diagnostic");
    }
    {
        Body b;
        b.func = FuncId(0);
        addBlock(b);
        // 缺少终结器（默认 Op::None/未设置）也必须被拒绝
        rebuild_preds(b);
        VerifyResult r = verify_body(b, "r10_no_term", MirPhase::PreOwnership, nullptr, {&tys});
        check(!r.ok(), "verify_body rejects block with invalid terminator");
    }
    if (fails == 0) std::printf("R10-OK\n");
    return fails == 0 ? 0 : 1;
}
