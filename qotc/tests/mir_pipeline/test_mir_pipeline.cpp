// QOT-MIR core passes unit tests (ty_lattice / ownership_elaborate / verify).
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "qot/mir.h"
#include "qot/mir_module.h"
#include "qot/mir_ops.h"
#include "qot/pass_core.h"
#include "qot/pass_inline.h"
#include "qot/pass_opt.h"
#include "qot/passes.h"
#include "qot/ty.h"
#include "qot/verify.h"

using namespace qotc;

static int g_checks = 0;
static int g_fails = 0;

#define CHECK(cond, what)                                                       \
    do {                                                                        \
        ++g_checks;                                                             \
        if (!(cond)) {                                                          \
            ++g_fails;                                                          \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));        \
        }                                                                       \
    } while (0)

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

static Statement assignCopy(Place dst, Place src) {
    Statement s;
    s.op = Op::Assign;
    s.place = dst;
    s.rvalue.op = Op::Copy;
    s.rvalue.a = src;
    return s;
}

static Statement assignMove(Place dst, Place src) {
    Statement s;
    s.op = Op::Assign;
    s.place = dst;
    s.rvalue.op = Op::Move;
    s.rvalue.a = src;
    return s;
}

static Terminator retLocal(LocalId l) {
    Terminator t;
    t.op = Op::Return;
    t.place = Place::of(l);
    return t;
}

static Terminator retVoid() {
    Terminator t;
    t.op = Op::Return;
    return t;
}

static bool hasStmt(const Body& b, Op op, LocalId local) {
    for (uint32_t bi = 0; bi < b.blocks.len(); ++bi) {
        for (const Statement& s : b.blocks[BlockId(bi)].statements) {
            if (s.op == op && s.place.valid() && s.place.local == local) return true;
        }
    }
    return false;
}

static bool contains(const std::string& s, const char* needle) {
    return s.find(needle) != std::string::npos;
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    TyInterner tys;

    // ---- 1. ty_lattice：标量 Bin 推导并填充 result_ty ----
    {
        Body b;
        b.func = FuncId(0);
        addBlock(b);
        LocalId l0 = addLocal(b, tys.i64());
        LocalId l1 = addLocal(b, tys.i64(), true);
        LocalId l2 = addLocal(b, tys.i64());
        b.arg_count = 1;
        Statement bin;
        bin.op = Op::Assign;
        bin.place = Place::of(l2);
        bin.rvalue.op = Op::Bin;
        bin.rvalue.bin_op = MB_ADD;
        bin.rvalue.a = Place::of(l1);
        bin.rvalue.b = Place::of(l1);
        b.blocks[Body::entry()].statements.push_back(bin);
        b.blocks[Body::entry()].statements.push_back(assignCopy(Place::of(l0), Place::of(l2)));
        b.blocks[Body::entry()].terminator = retLocal(l0);
        rebuild_preds(b);
        PassContext ctx;
        ctx.types = &tys;
        bool ok = true;
        try {
            pass_ty_lattice(ctx, b);
        } catch (const std::exception& e) {
            ok = false;
            std::printf("unexpected ty_lattice error: %s\n", e.what());
        }
        CHECK(ok, "ty_lattice valid scalar body");
        CHECK(b.blocks[Body::entry()].statements[0].rvalue.result_ty == tys.i64(),
              "ty_lattice fills Bin result_ty");
        CHECK(verify_body(b, "ty_lattice", MirPhase::PreOwnership, nullptr, {&tys}).ok(),
              "valid body verifies");
    }

    // ---- 2. ty_lattice：动态 Any 赋值到标量槽必须报跨域（R5 无静默穿透）----
    {
        Body b;
        b.func = FuncId(0);
        addBlock(b);
        LocalId l0 = addLocal(b, tys.i64());
        LocalId l1 = addLocal(b, tys.any(), true);
        b.arg_count = 1;
        b.blocks[Body::entry()].statements.push_back(assignCopy(Place::of(l0), Place::of(l1)));
        b.blocks[Body::entry()].terminator = retLocal(l0);
        rebuild_preds(b);
        PassContext ctx;
        ctx.types = &tys;
        bool threw = false;
        std::string msg;
        try {
            pass_ty_lattice(ctx, b);
        } catch (const MirError& e) {
            threw = true;
            msg = e.what();
        }
        CHECK(threw && contains(msg, "跨域"), "ty_lattice rejects silent Any->I64 copy");
    }

    // ---- 3. ownership_elaborate：动态 Retain/Release 与 Return 清理 ----
    {
        Body b;
        b.func = FuncId(0);
        addBlock(b);
        LocalId l0 = addLocal(b, tys.any());
        LocalId l1 = addLocal(b, tys.any(), true);
        b.arg_count = 1;
        b.blocks[Body::entry()].statements.push_back(assignCopy(Place::of(l0), Place::of(l1)));
        b.blocks[Body::entry()].terminator = retLocal(l0);
        rebuild_preds(b);
        PassContext ctx;
        ctx.types = &tys;
        bool ok = true;
        try {
            pass_ownership_elaborate(ctx, b);
        } catch (const std::exception& e) {
            ok = false;
            std::printf("ownership error: %s\n", e.what());
        }
        CHECK(ok, "ownership dynamic copy succeeds");
        CHECK(b.phase == MirPhase::PostOwnership, "ownership sets PostOwnership phase");
        CHECK(hasStmt(b, Op::Retain, l1), "Copy of dynamic owned inserts Retain(src)");
        CHECK(hasStmt(b, Op::Release, l1), "owned param released before Return");
        CHECK(verify_body(b, "ownership", MirPhase::PostOwnership, nullptr, {&tys}).ok(),
              "ownership dynamic body verifies resource conservation");
        // 再次运行必须拒绝
        bool threw = false;
        try {
            pass_ownership_elaborate(ctx, b);
        } catch (const MirError&) {
            threw = true;
        }
        CHECK(threw, "ownership_elaborate rejects second run");
    }

    // ---- 4. ownership_elaborate：Call 生成 unwind cleanup 块 ----
    {
        Body b;
        b.func = FuncId(0);
        addBlock(b);
        LocalId l0 = addLocal(b, tys.any());
        LocalId l1 = addLocal(b, tys.any(), true);
        (void)l0;
        b.arg_count = 1;
        BlockId bb1 = addBlock(b);
        Terminator call;
        call.op = Op::Call;
        call.callee = FuncId(0);
        const uint32_t off = static_cast<uint32_t>(b.operand_pool.size());
        b.operand_pool.push_back(Place::of(l1));
        call.operands.off = off;
        call.operands.n = 1;
        call.target = bb1;
        b.blocks[Body::entry()].terminator = call;
        b.blocks[bb1].terminator = retVoid();
        rebuild_preds(b);
        PassContext ctx;
        ctx.types = &tys;
        bool ok = true;
        try {
            pass_ownership_elaborate(ctx, b);
        } catch (const std::exception& e) {
            ok = false;
            std::printf("ownership call error: %s\n", e.what());
        }
        CHECK(ok, "ownership Call elaboration succeeds");
        CHECK(b.blocks[Body::entry()].terminator.unwind.valid(),
              "Call with owned active operand gets unwind cleanup edge");
        VerifyResult vr = verify_body(b, "ownership", MirPhase::PostOwnership, nullptr, {&tys});
        CHECK(vr.ok(), "Call unwind body verifies");
        bool cleanupReleases = false;
        if (b.blocks[Body::entry()].terminator.unwind.valid()) {
            const BlockId cu = b.blocks[Body::entry()].terminator.unwind;
            const BlockData& cb = b.blocks[cu];
            cleanupReleases = !cb.statements.empty() &&
                              cb.statements[0].op == Op::Release &&
                              cb.terminator.op == Op::Throw;
        }
        CHECK(cleanupReleases, "cleanup block releases owned locals then rethrows");
    }

    // ---- 5. ownership_elaborate：可鉴符堆对象走 Drop（不是 Release/Retain）----
    {
        Body b;
        b.func = FuncId(0);
        addBlock(b);
        LocalId l0 = addLocal(b, tys.str());
        LocalId l1 = addLocal(b, tys.str(), true);
        LocalId l2 = addLocal(b, tys.str());
        (void)l0;
        b.arg_count = 1;
        b.blocks[Body::entry()].statements.push_back(assignMove(Place::of(l2), Place::of(l1)));
        b.blocks[Body::entry()].terminator = retVoid();
        rebuild_preds(b);
        PassContext ctx;
        ctx.types = &tys;
        bool ok = true;
        try {
            pass_ownership_elaborate(ctx, b);
        } catch (const std::exception& e) {
            ok = false;
            std::printf("ownership typed error: %s\n", e.what());
        }
        CHECK(ok, "ownership typed Move succeeds");
        CHECK(hasStmt(b, Op::Drop, l2), "typed heap object dropped at scope exit");
        CHECK(!hasStmt(b, Op::Release, l2) && !hasStmt(b, Op::Retain, l2),
              "typed heap object does not use RC ops");
        CHECK(verify_body(b, "ownership", MirPhase::PostOwnership, nullptr, {&tys}).ok(),
              "typed Drop body verifies");
        // 可鉴符对象 Copy 必须报错（值语义深拷贝未实现）
        Body b2;
        b2.func = FuncId(0);
        addBlock(b2);
        LocalId a0 = addLocal(b2, tys.str());
        LocalId a1 = addLocal(b2, tys.str(), true);
        LocalId a2 = addLocal(b2, tys.str());
        (void)a0;
        b2.arg_count = 1;
        b2.blocks[Body::entry()].statements.push_back(assignCopy(Place::of(a2), Place::of(a1)));
        b2.blocks[Body::entry()].terminator = retVoid();
        rebuild_preds(b2);
        bool threw = false;
        try {
            pass_ownership_elaborate(ctx, b2);
        } catch (const MirError&) {
            threw = true;
        }
        CHECK(threw, "typed heap Copy rejected instead of double-free");
    }

    // ---- simplify / copyprop / cse / deadcode ----
    PassContext ctx;
    ctx.types = &tys;
    {
        Body b;
        b.func = FuncId(0);
        BlockId e = addBlock(b);
        BlockId t = addBlock(b);
        BlockId x = addBlock(b);
        LocalId l0 = addLocal(b, tys.i64());
        LocalId l1 = addLocal(b, tys.i64(), true);
        b.arg_count = 1;
        Statement nop; nop.op = Op::Nop;
        b.blocks[e].statements.push_back(nop);
        b.blocks[e].statements.push_back(assignCopy(Place::of(l1), Place::of(l1)));
        Terminator g1; g1.op = Op::Goto; g1.target = t;
        b.blocks[e].terminator = g1;
        Terminator g2; g2.op = Op::Goto; g2.target = x;
        b.blocks[t].terminator = g2;
        b.blocks[x].terminator = retLocal(l1);
        rebuild_preds(b);
        pass_simplify(ctx, b);
        CHECK(b.blocks[e].statements.empty(), "simplify removes Nop and self-copy");
        CHECK(b.blocks[e].terminator.target == x, "simplify collapses goto trampoline");
        CHECK(verify_body(b, "simplify", MirPhase::PreOwnership, nullptr, {&tys}).ok(),
              "simplify preserves verify");
    }
    {
        Body b;
        b.func = FuncId(0);
        BlockId e = addBlock(b);
        LocalId l0 = addLocal(b, tys.i64());
        LocalId l1 = addLocal(b, tys.i64(), true);
        LocalId l2 = addLocal(b, tys.i64());
        LocalId l3 = addLocal(b, tys.i64());
        LocalId dead = addLocal(b, tys.i64());
        b.arg_count = 1;
        b.blocks[e].statements.push_back(assignCopy(Place::of(l2), Place::of(l1)));
        b.blocks[e].statements.push_back(assignCopy(Place::of(l3), Place::of(l2)));
        Statement c; c.op = Op::Assign; c.place = Place::of(dead);
        c.rvalue.op = Op::Const; c.rvalue.constant = b.consts.push(ConstValue::make_int(99));
        c.rvalue.result_ty = tys.i64();
        b.blocks[e].statements.push_back(c);
        b.blocks[e].terminator = retLocal(l3);
        rebuild_preds(b);
        pass_copyprop(ctx, b);
        CHECK(b.blocks[e].statements[1].rvalue.a.local == l1,
              "copyprop forwards l1 through l2 into l3");
        pass_deadcode(ctx, b);
        CHECK(b.blocks[e].statements.size() == 1, "deadcode removes dead temp const");
        CHECK(b.blocks[e].statements[0].rvalue.a.local == l1,
              "deadcode keeps the live copy");
        CHECK(verify_body(b, "deadcode", MirPhase::PreOwnership, nullptr, {&tys}).ok(),
              "copyprop+deadcode preserves verify");
    }
    {
        Body b;
        b.func = FuncId(0);
        BlockId e = addBlock(b);
        LocalId l0 = addLocal(b, tys.i64());
        LocalId l1 = addLocal(b, tys.i64(), true);
        LocalId l2 = addLocal(b, tys.i64(), true);
        LocalId t1 = addLocal(b, tys.i64());
        LocalId t2 = addLocal(b, tys.i64());
        b.arg_count = 2;
        auto binStmt = [&](LocalId dst) {
            Statement s; s.op = Op::Assign; s.place = Place::of(dst);
            s.rvalue.op = Op::Bin; s.rvalue.bin_op = MB_ADD;
            s.rvalue.a = Place::of(l1); s.rvalue.b = Place::of(l2);
            s.rvalue.result_ty = tys.i64();
            return s;
        };
        b.blocks[e].statements.push_back(binStmt(t1));
        b.blocks[e].statements.push_back(binStmt(t2));
        b.blocks[e].terminator = retLocal(t2);
        rebuild_preds(b);
        pass_cse(ctx, b);
        CHECK(b.blocks[e].statements[1].rvalue.op == Op::Copy &&
              b.blocks[e].statements[1].rvalue.a.local == t1,
              "cse replaces redundant Bin with Copy of first result");
        CHECK(verify_body(b, "cse", MirPhase::PreOwnership, nullptr, {&tys}).ok(),
              "cse preserves verify");
    }

    // inline pass（Go 预算 80）：小函数内联后 Call 消失，verify 仍通过
    {
        TyInterner tys;
        MirModule mod(&tys);
        FnSig sig;
        sig.ret = tys.i64();
        sig.params.push_back(tys.i64());
        FuncId calleeId = mod.add_user("double", sig);
        Body& callee = mod.body(calleeId);
        BlockId ce = Body::entry();
        LocalId arg = LocalId(1);
        LocalId t = addLocal(callee, tys.i64());
        Statement s;
        s.op = Op::Assign;
        s.place = Place::of(t);
        s.rvalue.op = Op::Bin;
        s.rvalue.bin_op = MB_ADD;
        s.rvalue.a = Place::of(arg);
        s.rvalue.b = Place::of(arg);
        s.rvalue.result_ty = tys.i64();
        callee.blocks[ce].statements.push_back(s);
        callee.blocks[ce].terminator = retLocal(t);
        rebuild_preds(callee);

        FnSig mainSig;
        mainSig.ret = tys.none();
        FuncId mainId = mod.add_user("<main>", mainSig);
        Body& main = mod.body(mainId);
        BlockId me = addBlock(main);
        LocalId a0 = addLocal(main, tys.i64());
        ConstId c0 = main.consts.push(ConstValue::make_int(21));
        Statement cs;
        cs.op = Op::Assign;
        cs.place = Place::of(a0);
        cs.rvalue.op = Op::Const;
        cs.rvalue.constant = c0;
        cs.rvalue.result_ty = tys.i64();
        main.blocks[me].statements.push_back(cs);
        LocalId res = addLocal(main, tys.i64());
        Terminator call;
        call.op = Op::Call;
        call.callee = calleeId;
        call.place = Place::of(res);
        call.operands.off = static_cast<uint32_t>(main.operand_pool.size());
        call.operands.n = 1;
        main.operand_pool.push_back(Place::of(a0));
        call.target = addBlock(main);
        main.blocks[me].terminator = call;
        main.blocks[call.target].terminator = retLocal(Body::return_local());
        rebuild_preds(main);

        uint32_t callsBefore = 0;
        for (uint32_t bi = 0; bi < main.blocks.len(); ++bi)
            if (main.blocks[BlockId(bi)].terminator.op == Op::Call) ++callsBefore;
        CHECK(callsBefore == 1, "inline unit: Call exists before pass");

        PassContext ctx;
        ctx.types = &tys;
        ctx.module = &mod;
        pass_inline(ctx, main);
        uint32_t callsAfter = 0;
        for (uint32_t bi = 0; bi < main.blocks.len(); ++bi)
            if (main.blocks[BlockId(bi)].terminator.op == Op::Call) ++callsAfter;
        CHECK(callsAfter == 0, "inline pass eliminates small callee Call");
        CHECK(verify_body(main, "inline", MirPhase::PreOwnership, nullptr, {&tys}).ok(),
              "inline preserves verify");
    }

    std::printf("== %d checks, %d failures ==\n", g_checks, g_fails);
    return g_fails == 0 ? 0 : 1;
}
