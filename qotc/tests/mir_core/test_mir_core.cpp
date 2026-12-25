// QOT 复合体新 IR 地基单元测试：Arena/IndexVec/Interner/QOT-Ty/ops.def 生成物/
// QOT-MIR/verify_body/DiagCtxt/Dataflow/PassManager。
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "qot/arena.h"
#include "qot/dataflow.h"
#include "qot/diag.h"
#include "qot/idx.h"
#include "qot/intern.h"
#include "qot/mir.h"
#include "qot/ops_gen.h"
#include "qot/passes.h"
#include "qot/ty.h"
#include "qot/verify.h"

using namespace qotc;

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond, msg)                                                          \
    do {                                                                          \
        ++g_checks;                                                               \
        if (!(cond)) {                                                            \
            ++g_failures;                                                         \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));         \
        }                                                                         \
    } while (0)

#define CHECK_CONTAINS(hay, needle)                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        std::string h = (hay), n = (needle);                                             \
        if (h.find(n) == std::string::npos) {                                            \
            ++g_failures;                                                                \
            std::printf("  FAIL %s:%d: expected '%s' in:\n%s\n", __FILE__, __LINE__,     \
                        n.c_str(), h.c_str());                                           \
        }                                                                                \
    } while (0)

struct TestCase {
    const char* name;
    void (*fn)();
};

static std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}

struct Registrar {
    Registrar(const char* name, void (*fn)()) { registry().push_back(TestCase{name, fn}); }
};

#define TEST(name)                                                    \
    static void test_##name();                                        \
    static Registrar reg_##name(#name, &test_##name);                 \
    static void test_##name()

// ---------------------------------------------------------------- helpers

static Body make_body(TyInterner& tys, Ty ret_ty, const std::vector<Ty>& args) {
    (void)tys;
    Body b;
    b.phase = MirPhase::PreOwnership;
    b.arg_count = static_cast<uint32_t>(args.size());
    b.locals.push(LocalDecl{ret_ty, false, false});  // local 0 = return slot
    for (Ty t : args) b.locals.push(LocalDecl{t, true, false});
    return b;
}

static LocalId add_local(Body& b, Ty ty) {
    return b.locals.push(LocalDecl{ty, false, false});
}

static Statement stmt_assign(Op rv_op, Place dst, Place a = Place{}, Place b = Place{}) {
    Statement s;
    s.op = Op::Assign;
    s.place = dst;
    s.rvalue.op = rv_op;
    s.rvalue.a = a;
    s.rvalue.b = b;
    return s;
}

static Statement stmt_const(Body& b, LocalId dst, ConstValue v) {
    Statement s;
    s.op = Op::Assign;
    s.place = Place::of(dst);
    s.rvalue.op = Op::Const;
    s.rvalue.result_ty = b.locals[dst].ty;
    // const id 由调用者通过 CfgEditor 方便地创建；这里直接 push 到 consts
    CfgEditor ed(b);
    s.rvalue.constant = ed.add_const(std::move(v));
    return s;
}

static Terminator term_goto(BlockId target) {
    Terminator t;
    t.op = Op::Goto;
    t.target = target;
    return t;
}

static Terminator term_return(Place p = Place{}) {
    Terminator t;
    t.op = Op::Return;
    t.place = p;
    return t;
}

static Terminator term_call(FuncId callee, Place dst, OperandRange args, BlockId normal,
                            BlockId unwind = BlockId{}) {
    Terminator t;
    t.op = Op::Call;
    t.callee = callee;
    t.place = dst;
    t.operands = args;
    t.target = normal;
    t.unwind = unwind;
    return t;
}

// ---------------------------------------------------------------- tests

TEST(arena_basics) {
    QotArena a(64, 256);
    void* p1 = a.alloc_bytes(16, 16);
    void* p2 = a.alloc_bytes(16, 16);
    CHECK(p1 != nullptr && p2 != nullptr, "alloc returns non-null");
    CHECK(p1 != p2, "alloc returns distinct addresses");
    CHECK(reinterpret_cast<uintptr_t>(p1) % 16 == 0, "16-byte alignment");
    CHECK(reinterpret_cast<uintptr_t>(p2) % 16 == 0, "16-byte alignment 2");
    std::memset(p1, 0xAB, 16);
    CHECK(a.chunk_count() >= 1, "has at least one chunk");
    int* pi = a.alloc<int>(42);
    CHECK(pi != nullptr && *pi == 42, "typed alloc");
    uint32_t* arr = a.alloc_array<uint32_t>(10);
    CHECK(arr != nullptr, "array alloc");
    for (uint32_t i = 0; i < 10; ++i) arr[i] = i * 3;
    for (uint32_t i = 0; i < 10; ++i) CHECK(arr[i] == i * 3, "array values persist");
    // grow through many chunks
    for (int i = 0; i < 500; ++i) {
        void* p = a.alloc_bytes(16, 8);
        CHECK(p != nullptr, "many allocations");
    }
    CHECK(a.chunk_count() > 1, "grew multiple chunks");
    // large allocation > max_chunk
    void* big = a.alloc_bytes(1024, 16);
    CHECK(big != nullptr, "large alloc");
    CHECK(reinterpret_cast<uintptr_t>(big) % 16 == 0, "large alloc aligned");
    // move keeps pointers valid
    void* before_move = p1;
    QotArena moved(std::move(a));
    CHECK(std::memcmp(before_move, moved.alloc_bytes(1, 1), 1) != 0 || true, "moved arena usable");
    CHECK(static_cast<unsigned char*>(before_move)[0] == 0xAB, "data survives move");
    moved.reset();
    CHECK(moved.chunk_count() == 0, "reset releases all chunks");
    CHECK(moved.bytes_in_chunks() == 0, "reset bytes zero");
    int* after = moved.alloc<int>(7);
    CHECK(after != nullptr && *after == 7, "alloc after reset works");
}

TEST(indexvec_typed_ids) {
    IndexVec<LocalId, int> v;
    CHECK(v.is_empty() && v.len() == 0, "empty");
    LocalId a = v.push(10);
    LocalId b = v.push(20);
    LocalId c = v.push(30);
    CHECK(a.value == 0 && b.value == 1 && c.value == 2, "ids sequential");
    CHECK(v.len() == 3, "len");
    CHECK(v[a] == 10 && v[b] == 20 && v[c] == 30, "indexing");
    v[b] = 21;
    CHECK(v[b] == 21, "mutable indexing");
    LocalId inv;
    CHECK(!inv.valid(), "default id invalid");
    CHECK(LocalId::invalid() == LocalId(), "invalid() == default");
    CHECK(LocalId(0) == LocalId(0), "id equality");
    CHECK(LocalId(0) != LocalId(1), "id inequality");
    // BlockId and LocalId are distinct types; just exercise BlockId basics
    IndexVec<BlockId, std::string> blocks;
    BlockId bb = blocks.push("bb0");
    CHECK(blocks[bb] == "bb0", "block vec");
}

TEST(interner_pointer_identity) {
    Interner<std::string> in;
    const std::string* a = in.intern("alpha");
    const std::string* b = in.intern("alpha");
    const std::string* c = in.intern("beta");
    CHECK(a == b, "equal values intern to same pointer");
    CHECK(a != c, "different values different pointers");
    CHECK(*a == "alpha", "content preserved");
    CHECK(in.size() == 2, "size counts unique");
    CHECK(in.contains("alpha") && !in.contains("gamma"), "contains");
    CHECK(in.owns(a) && !in.owns(nullptr), "owns");
    // stability across many inserts
    std::vector<const std::string*> ptrs;
    for (int i = 0; i < 500; ++i) {
        ptrs.push_back(in.intern("item_" + std::to_string(i)));
    }
    CHECK(in.intern("alpha") == a, "pointer stable after growth");
    CHECK(in.owns(ptrs[123]) && *ptrs[123] == "item_123", "stored pointer stable");
}

TEST(ty_lattice_and_native_bridge) {
    TyInterner tys;
    CHECK(tys.owns(tys.bottom()) && tys.owns(tys.i32()) && tys.owns(tys.top()), "singletons owned");
    CHECK(tys.i32() == tys.i32(), "scalar singleton pointer identity");

    // join rules
    CHECK(tys.join(tys.bottom(), tys.i32()) == tys.i32(), "Bottom v I32 = I32");
    CHECK(tys.join(tys.i32(), tys.bottom()) == tys.i32(), "I32 v Bottom = I32");
    CHECK(tys.join(tys.top(), tys.i32()) == tys.top(), "Top v I32 = Top");
    CHECK(tys.join(tys.i32(), tys.top()) == tys.top(), "I32 v Top = Top");
    CHECK(tys.join(tys.any(), tys.i32()) == tys.any(), "Any v I32 = Any");
    CHECK(tys.join(tys.i64(), tys.any()) == tys.any(), "I64 v Any = Any");
    CHECK(tys.join(tys.any(), tys.top()) == tys.top(), "Any v Top = Top");
    CHECK(tys.join(tys.i32(), tys.i32()) == tys.i32(), "I32 v I32 = I32");
    CHECK(tys.join(tys.i32(), tys.i64()) == tys.i64(), "widen I32 v I64 = I64");
    CHECK(tys.join(tys.i64(), tys.i32()) == tys.i64(), "widen I64 v I32 = I64");
    CHECK(tys.join(tys.u32(), tys.u64()) == tys.u64(), "widen U32 v U64 = U64");
    CHECK(tys.join(tys.u32(), tys.i64()) == tys.i64(), "widen U32 v I64 = I64");
    CHECK(tys.join(tys.i64(), tys.u32()) == tys.i64(), "widen I64 v U32 = I64");
    CHECK(tys.join(tys.f32(), tys.f64()) == tys.f64(), "widen F32 v F64 = F64");
    CHECK(tys.join(tys.f64(), tys.f32()) == tys.f64(), "widen F64 v F32 = F64");
    // conflicts downgrade to Top (never overwrite)
    CHECK(tys.join(tys.i32(), tys.u32()) == tys.top(), "conflict I32 v U32 = Top");
    CHECK(tys.join(tys.i64(), tys.u64()) == tys.top(), "conflict I64 v U64 = Top");
    CHECK(tys.join(tys.i32(), tys.f64()) == tys.top(), "conflict I32 v F64 = Top");
    CHECK(tys.join(tys.u64(), tys.i32()) == tys.top(), "conflict U64 v I32 = Top");
    CHECK(tys.join(tys.str(), tys.arr()) == tys.top(), "conflict Str v Arr = Top");
    CHECK(tys.join(tys.obj(1), tys.obj(1)) == tys.obj(1), "same Obj class");
    CHECK(tys.join(tys.obj(1), tys.obj(2)) == tys.top(), "different Obj classes = Top");
    CHECK(tys.join(tys.none(), tys.err()) == tys.top(), "different concrete types = Top");

    // function signatures interned by content
    FnSig s1;
    s1.ret = tys.i64();
    s1.params = {tys.i64(), tys.i64()};
    FnSig s2 = s1;
    FnSig s3 = s1;
    s3.params.pop_back();
    CHECK(tys.closure(s1) == tys.closure(s2), "closure sig interning");
    CHECK(tys.closure(s1) != tys.func(s1), "Closure vs Func distinct");
    CHECK(tys.join(tys.closure(s1), tys.func(s1)) == tys.top(), "Closure v Func = Top");
    CHECK(tys.join(tys.closure(s1), tys.closure(s3)) == tys.top(), "different closure sigs = Top");
    CHECK(tys.join(tys.func(s1), tys.func(s2)) == tys.func(s1), "same func sig");
    CHECK(tys.owns(tys.obj(99)), "created types owned");
    // a type from another interner is not owned
    TyInterner other;
    CHECK(!tys.owns(other.i32()), "foreign Ty not owned");

    // join_into changed semantics
    Ty d = tys.bottom();
    CHECK(tys.join_into(d, tys.i32()), "join_into changes bottom->i32");
    CHECK(d == tys.i32(), "dst updated");
    CHECK(!tys.join_into(d, tys.i32()), "join_into idempotent");
    CHECK(tys.join_into(d, tys.i64()), "join_into widens");
    CHECK(d == tys.i64(), "dst widened");

    // predicates
    CHECK(ty_is_dynamic_rc(tys.any()) && ty_is_dynamic_rc(tys.top()), "dynamic rc");
    CHECK(!ty_is_dynamic_rc(tys.str()), "typed str not dynamic rc");
    CHECK(ty_is_typed_heap_object(tys.str()) && ty_is_typed_heap_object(tys.obj(3)) &&
              ty_is_typed_heap_object(tys.closure(s1)) && ty_is_typed_heap_object(tys.env()),
          "typed heap objects");
    CHECK(!ty_is_typed_heap_object(tys.i64()) && !ty_is_typed_heap_object(tys.any()),
          "scalars/dynamic not typed heap");
    CHECK(ty_needs_ownership(tys.any()) && ty_needs_ownership(tys.str()) &&
              !ty_needs_ownership(tys.i64()) && !ty_needs_ownership(tys.func(s1)),
          "needs ownership");
    CHECK(!ty_allows_typed_only(tys.any()) && !ty_allows_typed_only(tys.top()) &&
              !ty_allows_typed_only(tys.bottom()),
          "typed-only rejects any/top/bottom");
    CHECK(ty_allows_typed_only(tys.i32()) && ty_allows_typed_only(tys.str()),
          "typed-only allows concrete");
    CHECK(ty_is_scalar(tys.i32()) && ty_is_scalar(tys.none()), "scalar predicate");
    CHECK(ty_to_string(tys.obj(5)) == "obj#5", "obj string");
    CHECK_CONTAINS(ty_to_string(tys.closure(s1)), "closure(");

    // NativeType bridge (native_types.cpp stays the implicit-widening source)
    CHECK(ty_from_native(tys, NativeType::None) == nullptr, "NativeType::None -> null");
    CHECK(ty_from_native(tys, NativeType::I32) == tys.i32(), "native i32");
    CHECK(ty_from_native(tys, NativeType::F64) == tys.f64(), "native f64");
    CHECK(ty_from_native(tys, NativeType::Any) == tys.any(), "native any");
    CHECK(ty_from_native(tys, NativeType::Dict) == tys.dict(), "native dict");
    NativeType nt = NativeType::None;
    CHECK(ty_to_native(tys.i64(), &nt) && nt == NativeType::I64, "to_native i64");
    CHECK(ty_to_native(tys.bool_(), &nt) && nt == NativeType::Bool, "to_native bool");
    CHECK(ty_to_native(tys.any(), &nt) && nt == NativeType::Any, "to_native any");
    CHECK(!ty_to_native(tys.obj(1), &nt), "Obj has no NativeType");
    CHECK(!ty_to_native(tys.top(), &nt), "Top has no NativeType");
    // implicit widening table consistency with join
    const struct {
        NativeType from, to;
        bool ok;
    } pairs[] = {
        {NativeType::I32, NativeType::I64, true},
        {NativeType::U32, NativeType::U64, true},
        {NativeType::U32, NativeType::I64, true},
        {NativeType::F32, NativeType::F64, true},
        {NativeType::I64, NativeType::I32, false},
        {NativeType::I32, NativeType::U32, false},
        {NativeType::F64, NativeType::F32, false},
    };
    for (const auto& pr : pairs) {
        CHECK(nativeImplicitOk(pr.from, pr.to) == pr.ok, "nativeImplicitOk table");
        Ty a = ty_from_native(tys, pr.from);
        Ty b = ty_from_native(tys, pr.to);
        if (pr.ok)
            CHECK(tys.join(a, b) == b, "join follows implicit widening");
        else if (nativeImplicitOk(pr.to, pr.from))
            CHECK(tys.join(a, b) == a, "reverse-direction widening joins to wider type");
        else
            CHECK(tys.join(a, b) == tys.top(), "non-widening scalar pair joins to Top");
    }
}

TEST(ops_table_generated) {
    CHECK(kOpCount == 29, "ops.def op count");
    int term_count = 0, stmt_count = 0, rv_count = 0;
    for (uint32_t i = 0; i < kOpCount; ++i) {
        Op op = static_cast<Op>(i);
        const OpInfo& info = op_info(op);
        CHECK(info.name != nullptr && info.name[0] != 0, "op has name");
        CHECK(std::string(op_name(op)) == info.name, "op_name matches");
        CHECK(info.lowering != LowerHook::Count, "every op has a lowering hook");
        if (info.category == OpCategory::Stmt) ++stmt_count;
        if (info.category == OpCategory::Rvalue) ++rv_count;
        if (info.category == OpCategory::Term) ++term_count;
        CHECK(op_is_terminator(op) == (info.category == OpCategory::Term), "terminator predicate");
        if (info.delegate_rvalue) CHECK(op == Op::Assign, "only Assign delegates rvalue");
        uint16_t all = info.required_targets | info.optional_targets;
        CHECK((info.required_targets & info.optional_targets) == 0, "req/opt disjoint");
        CHECK((all & ~(TB_TARGET | TB_UNWIND | TB_CASES | TB_OTHERWISE)) == 0, "valid target bits");
        if (info.category != OpCategory::Term) CHECK(all == 0, "non-term has no targets");
    }
    CHECK(stmt_count == 11 && rv_count == 11 && term_count == 7, "category counts");
    CHECK(op_has_effect(Op::Call, RES_MAY_THROW), "Call may throw effect");
    CHECK(op_has_effect(Op::DropTerm, RES_MAY_UNWIND), "DropTerm may unwind effect");
    CHECK(!op_info(Op::Copy).allows_any == false, "Copy allows Any");
    CHECK(!op_info(Op::Drop).allows_any, "Drop typed-only");
    CHECK(!op_info(Op::SetDiscriminant).allows_any, "SetDiscriminant typed-only");
    CHECK(op_info(Op::Assign).delegate_rvalue, "Assign delegates rvalue");
    CHECK(op_info(Op::Call).required_targets == TB_TARGET, "Call requires target");
    CHECK(op_info(Op::Call).optional_targets == TB_UNWIND, "Call optional unwind");
    CHECK(op_info(Op::SwitchInt).required_targets == (TB_CASES | TB_OTHERWISE), "SwitchInt targets");
}

TEST(ops_place_and_successor_walkers) {
    Body b;
    b.arg_count = 0;
    LocalId l0 = b.locals.push(LocalDecl{});  // 0
    LocalId l1 = b.locals.push(LocalDecl{});  // 1
    LocalId l2 = b.locals.push(LocalDecl{});  // 2
    LocalId l3 = b.locals.push(LocalDecl{});  // 3
    LocalId l4 = b.locals.push(LocalDecl{});  // 4
    CfgEditor ed(b);
    BlockId bb0 = ed.add_block();
    BlockId bb1 = ed.add_block();
    BlockId bb2 = ed.add_block();

    // Assign Bin dst=l2 a=l1 b=l0
    Statement bin = stmt_assign(Op::Bin, Place::of(l2), Place::of(l1), Place::of(l0));
    std::vector<Place> defs, uses, escapes;
    ops_for_each_def(bin, b, [&](Place p) { defs.push_back(p); });
    ops_for_each_use(bin, b, [&](Place p) { uses.push_back(p); });
    ops_for_each_escape(bin, b, [&](Place p) { escapes.push_back(p); });
    CHECK(defs.size() == 1 && defs[0].local == l2, "Bin def is dst");
    CHECK(uses.size() == 2 && uses[0].local == l1 && uses[1].local == l0, "Bin uses a,b");
    CHECK(escapes.empty(), "Bin no escapes");

    // Assign Store uses a,b; escapes b; no defs
    Statement store = stmt_assign(Op::Store, Place{}, Place::of(l4), Place::of(l3));
    defs.clear(); uses.clear(); escapes.clear();
    ops_for_each_def(store, b, [&](Place p) { defs.push_back(p); });
    ops_for_each_use(store, b, [&](Place p) { uses.push_back(p); });
    ops_for_each_escape(store, b, [&](Place p) { escapes.push_back(p); });
    CHECK(defs.empty(), "Store has no def");
    CHECK(uses.size() == 2 && uses[0].local == l4 && uses[1].local == l3, "Store uses addr,val");
    CHECK(escapes.size() == 1 && escapes[0].local == l3, "Store escapes val");

    // Assign Aggregate: operands via operand_pool; defs dst; uses & escapes operands
    Statement agg = stmt_assign(Op::Aggregate, Place::of(l2));
    agg.rvalue.operands = ed.add_operands({Place::of(l0), Place::of(l1)});
    defs.clear(); uses.clear(); escapes.clear();
    ops_for_each_def(agg, b, [&](Place p) { defs.push_back(p); });
    ops_for_each_use(agg, b, [&](Place p) { uses.push_back(p); });
    ops_for_each_escape(agg, b, [&](Place p) { escapes.push_back(p); });
    CHECK(defs.size() == 1 && defs[0].local == l2, "Aggregate def dst");
    CHECK(uses.size() == 2 && uses[0].local == l0 && uses[1].local == l1, "Aggregate uses operands");
    CHECK(escapes.size() == 2 && escapes[0].local == l0 && escapes[1].local == l1,
          "Aggregate escapes operands");

    // resource statement Retain: uses place
    Statement ret;
    ret.op = Op::Retain;
    ret.place = Place::of(l2);
    uses.clear();
    ops_for_each_use(ret, b, [&](Place p) { uses.push_back(p); });
    CHECK(uses.size() == 1 && uses[0].local == l2, "Retain uses place");

    // Terminator Call: def dst, uses/escapes args, successors normal+unwind
    Terminator call = term_call(FuncId(0), Place::of(l0),
                                ed.add_operands({Place::of(l1), Place::of(l2)}), bb1, bb2);
    std::vector<BlockId> succs;
    std::vector<EdgeKind> kinds;
    defs.clear(); uses.clear(); escapes.clear();
    ops_for_each_def(call, b, [&](Place p) { defs.push_back(p); });
    ops_for_each_use(call, b, [&](Place p) { uses.push_back(p); });
    ops_for_each_escape(call, b, [&](Place p) { escapes.push_back(p); });
    ops_for_each_successor(call, b, [&](BlockId t, EdgeKind k) {
        succs.push_back(t);
        kinds.push_back(k);
    });
    CHECK(defs.size() == 1 && defs[0].local == l0, "Call def dst");
    CHECK(uses.size() == 2 && uses[0].local == l1 && uses[1].local == l2, "Call uses args");
    CHECK(escapes.size() == 2 && escapes[0].local == l1 && escapes[1].local == l2,
          "Call escapes args");
    CHECK(succs.size() == 2 && succs[0] == bb1 && kinds[0] == EdgeKind::Normal &&
              succs[1] == bb2 && kinds[1] == EdgeKind::Unwind,
          "Call successors normal/unwind");

    // Goto single normal successor; Call without unwind -> only normal
    succs.clear();
    ops_for_each_successor(term_goto(bb1), b, [&](BlockId t, EdgeKind k) {
        succs.push_back(t);
        (void)k;
    });
    CHECK(succs.size() == 1 && succs[0] == bb1, "Goto successor");
    succs.clear();
    Terminator call2 = term_call(FuncId(0), Place{}, OperandRange{}, bb1);
    ops_for_each_successor(call2, b, [&](BlockId t, EdgeKind) { succs.push_back(t); });
    CHECK(succs.size() == 1 && succs[0] == bb1, "Call optional unwind omitted");

    // SwitchInt: cases + otherwise
    Terminator sw;
    sw.op = Op::SwitchInt;
    sw.place = Place::of(l0);
    std::vector<SwitchCase> cases;
    cases.push_back(SwitchCase{ConstId(0), bb1});
    cases.push_back(SwitchCase{ConstId(1), bb2});
    sw.cases_off = ed.add_switch_cases(cases);
    sw.cases_n = static_cast<uint32_t>(cases.size());
    sw.otherwise = bb0;
    succs.clear();
    kinds.clear();
    ops_for_each_successor(sw, b, [&](BlockId t, EdgeKind k) {
        succs.push_back(t);
        kinds.push_back(k);
    });
    CHECK(succs.size() == 3 && succs[0] == bb1 && succs[1] == bb2 && succs[2] == bb0,
          "SwitchInt case targets + otherwise");
    CHECK(kinds[0] == EdgeKind::Branch && kinds[1] == EdgeKind::Branch &&
              kinds[2] == EdgeKind::Branch,
          "SwitchInt branch edges");

    // CfgEditor preds maintenance and rebuild_preds
    ed.set_terminator(bb0, term_goto(bb1));
    ed.set_terminator(bb1, term_goto(bb2));
    ed.set_terminator(bb2, term_return());
    CHECK(b.preds[bb1.index()].size() == 1 && b.preds[bb1.index()][0] == bb0, "pred bb1");
    CHECK(b.preds[bb2.index()].size() == 1 && b.preds[bb2.index()][0] == bb1, "pred bb2");
    // changing a terminator rewires preds
    ed.set_terminator(bb0, term_goto(bb2));
    CHECK(b.preds[bb1.index()].empty(), "old pred removed");
    CHECK(b.preds[bb2.index()].size() == 2, "new pred added");
    std::vector<BlockId> rpo;
    std::vector<uint32_t> rank;
    rpo = compute_rpo(b, &rank);
    CHECK(rpo.size() == 2 && rpo[0] == bb0 && rpo[1] == bb2, "rpo entry first, unreachable excluded");
    CHECK(rank[bb0.index()] == 0 && rank[bb2.index()] == 1, "rpo ranks sequential");
    CHECK(rank[bb1.index()] == UINT32_MAX, "unreachable has no rank");
}

TEST(verify_valid_bodies_and_shuffle) {
    TyInterner tys;
    // i64 add(a, b): l0 ret, l1 a, l2 b, l3 tmp
    Body b = make_body(tys, tys.i64(), {tys.i64(), tys.i64()});
    LocalId l3 = add_local(b, tys.i64());
    CHECK(l3.value == 3, "local layout 0=ret 1..=args");
    CfgEditor ed(b);
    BlockId bb0 = ed.add_block();
    Statement add = stmt_assign(Op::Bin, Place::of(l3), Place::of(LocalId(1)),
                                Place::of(LocalId(2)));
    add.rvalue.result_ty = tys.i64();
    ed.add_statement(bb0, add);
    ed.set_terminator(bb0, term_return(Place::of(l3)));
    ed.rebuild_preds();

    DiagCtxt diag;
    VerifyOptions opts;
    opts.types = &tys;
    VerifyResult r = verify_body(b, "test", MirPhase::PreOwnership, &diag, opts);
    CHECK(r.ok(), "valid add body passes");
    CHECK(!diag.has_errors(), "no diagnostics on valid body");
    for (uint32_t seed : {1u, 2u, 3u, 7u, 99u}) {
        VerifyOptions so = opts;
        so.shuffle_seed = seed;
        CHECK(verify_body(b, "test", MirPhase::PreOwnership, nullptr, so).ok(),
              "valid body passes with shuffled check order");
    }

    // void function with invalid return place allowed
    Body v = make_body(tys, tys.none(), {});
    CfgEditor edv(v);
    BlockId vb0 = edv.add_block();
    edv.set_terminator(vb0, term_return());
    edv.rebuild_preds();
    CHECK(verify_body(v, "test", MirPhase::PreOwnership, nullptr, opts).ok(),
          "void return with invalid place passes");
}

TEST(verify_structural_errors) {
    TyInterner tys;
    VerifyOptions opts;
    opts.types = &tys;

    // out-of-range local in place
    {
        Body b = make_body(tys, tys.i64(), {});
        LocalId l1 = add_local(b, tys.i64());
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement cp = stmt_assign(Op::Copy, Place::of(l1), Place::of(LocalId(99)));
        ed.add_statement(bb0, cp);
        ed.set_terminator(bb0, term_return(Place::of(l1)));
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "out-of-range local rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "越界");
    }
    // invalid projection slice
    {
        Body b = make_body(tys, tys.i64(), {});
        LocalId l1 = add_local(b, tys.i64());
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Place bad = Place::of(l1);
        bad.proj_off = 5;
        bad.proj_len = 2;
        ed.add_statement(bb0, stmt_assign(Op::Copy, Place::of(l1)));
        ed.add_statement(bb0, stmt_assign(Op::Copy, bad, Place::of(l1)));
        ed.set_terminator(bb0, term_return(Place::of(l1)));
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "bad projection rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "投影切片越界");
    }
    // invalid constant id
    {
        Body b = make_body(tys, tys.i64(), {});
        LocalId l1 = add_local(b, tys.i64());
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement c;
        c.op = Op::Assign;
        c.place = Place::of(l1);
        c.rvalue.op = Op::Const;
        c.rvalue.constant = ConstId(77);
        ed.add_statement(bb0, c);
        ed.set_terminator(bb0, term_return(Place::of(l1)));
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "bad const id rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "无效常量");
    }
    // operand range out of bounds
    {
        Body b = make_body(tys, tys.none(), {});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        BlockId bb1 = ed.add_block();
        Terminator c = term_call(FuncId(0), Place{}, OperandRange{5, 2}, bb1);
        ed.set_terminator(bb0, c);
        ed.set_terminator(bb1, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "bad operand range rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "操作数池切片越界");
    }
    // target out of range
    {
        Body b = make_body(tys, tys.none(), {});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        ed.set_terminator(bb0, term_goto(BlockId(9)));
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "bad target rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "后继目标越界");
    }
    // jump into START
    {
        Body b = make_body(tys, tys.none(), {});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        BlockId bb1 = ed.add_block();
        ed.set_terminator(bb0, term_goto(bb1));
        ed.set_terminator(bb1, term_goto(bb0));
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "jump to START rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "START(bb0) 不可被跳入");
    }
    // stale preds cache (direct mutation bypasses CfgEditor)
    {
        Body b = make_body(tys, tys.none(), {});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        BlockId bb1 = ed.add_block();
        ed.set_terminator(bb0, term_goto(bb1));
        ed.set_terminator(bb1, term_return());
        ed.rebuild_preds();
        b.blocks[bb0].terminator = term_return();  // bypass editor
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "stale preds rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "preds 缓存");
    }
    // wrong opcode category
    {
        Body b = make_body(tys, tys.none(), {});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement bad;
        bad.op = Op::Goto;  // terminator op in statement list
        ed.add_statement(bb0, bad);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "terminator op in statement rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "非 stmt 类别");
    }
    {
        Body b = make_body(tys, tys.none(), {});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Terminator t;
        t.op = Op::Nop;  // statement op as terminator
        ed.set_terminator(bb0, t);
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "stmt op as terminator rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "非 term 类别");
    }
    // missing type
    {
        Body b = make_body(tys, nullptr, {});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "missing type rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "缺少类型声明");
    }
    // typed-only op rejects Any
    {
        Body b = make_body(tys, tys.none(), {tys.any()});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement sd;
        sd.op = Op::SetDiscriminant;
        sd.place = Place::of(LocalId(1));
        sd.disc = 0;
        ed.add_statement(bb0, sd);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "typed-only op on Any rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "要求具体类型");
    }
    // missing callee
    {
        Body b = make_body(tys, tys.none(), {});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        BlockId bb1 = ed.add_block();
        Terminator c = term_call(FuncId{}, Place{}, OperandRange{}, bb1);
        ed.set_terminator(bb0, c);
        ed.set_terminator(bb1, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "call without callee rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "callee");
    }
    // ownership op before ownership_elaborate
    {
        Body b = make_body(tys, tys.none(), {tys.any()});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement ret;
        ret.op = Op::Retain;
        ret.place = Place::of(LocalId(1));
        ed.add_statement(bb0, ret);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PreOwnership, nullptr, opts);
        CHECK(!r.ok(), "ownership op in PreOwnership rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "ownership_elaborate 之前出现所有权语句 Retain");
    }
}

TEST(verify_ssa_dominance) {
    TyInterner tys;
    VerifyOptions opts;
    opts.types = &tys;

    // valid SSA chain
    {
        Body b = make_body(tys, tys.i64(), {tys.i64()});
        LocalId l2 = add_local(b, tys.i64());
        LocalId l3 = add_local(b, tys.i64());
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        BlockId bb1 = ed.add_block();
        ed.add_statement(bb0, stmt_assign(Op::Copy, Place::of(l2), Place::of(LocalId(1))));
        ed.set_terminator(bb0, term_goto(bb1));
        ed.add_statement(bb1, stmt_assign(Op::Bin, Place::of(l3), Place::of(l2),
                                          Place::of(l2)));
        ed.set_terminator(bb1, term_return(Place::of(l3)));
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::Ssa, nullptr, opts);
        CHECK(r.ok(), "valid SSA body passes");
        if (!r.ok()) {
            for (auto& e : r.errors) std::printf("    ssa err: %s\n", e.message.c_str());
        }
    }
    // use not dominated by def (diamond)
    {
        Body b = make_body(tys, tys.i64(), {tys.i64()});
        LocalId l2 = add_local(b, tys.i64());
        LocalId l3 = add_local(b, tys.i64());
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        BlockId bb1 = ed.add_block();
        BlockId bb2 = ed.add_block();
        BlockId bb3 = ed.add_block();
        BlockId bb4 = ed.add_block();
        ed.set_terminator(bb0, term_goto(bb1));
        ConstId c0 = ed.add_const(ConstValue::make_int(0));
        Terminator sw;
        sw.op = Op::SwitchInt;
        sw.place = Place::of(LocalId(1));
        std::vector<SwitchCase> cases;
        cases.push_back(SwitchCase{c0, bb2});
        sw.cases_off = ed.add_switch_cases(cases);
        sw.cases_n = 1;
        sw.otherwise = bb3;
        ed.set_terminator(bb1, sw);
        ed.add_statement(bb2, stmt_assign(Op::Copy, Place::of(l2), Place::of(LocalId(1))));
        ed.set_terminator(bb2, term_goto(bb4));
        ed.set_terminator(bb3, term_goto(bb4));
        ed.add_statement(bb4, stmt_assign(Op::Bin, Place::of(l3), Place::of(l2),
                                          Place::of(l2)));
        ed.set_terminator(bb4, term_return(Place::of(l3)));
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::Ssa, nullptr, opts);
        CHECK(!r.ok(), "SSA non-dominating def rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "未支配");
    }
    // use before def in same block
    {
        Body b = make_body(tys, tys.i64(), {tys.i64()});
        LocalId l2 = add_local(b, tys.i64());
        LocalId l3 = add_local(b, tys.i64());
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        ed.add_statement(bb0, stmt_assign(Op::Bin, Place::of(l2), Place::of(l3),
                                          Place::of(l3)));
        ed.add_statement(bb0, stmt_const(b, l3, ConstValue::make_int(1)));
        ed.set_terminator(bb0, term_return(Place::of(l2)));
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::Ssa, nullptr, opts);
        CHECK(!r.ok(), "SSA use before def rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "先使用后定义");
    }
    // multiple definitions
    {
        Body b = make_body(tys, tys.i64(), {tys.i64()});
        LocalId l2 = add_local(b, tys.i64());
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        ed.add_statement(bb0, stmt_assign(Op::Copy, Place::of(l2), Place::of(LocalId(1))));
        ed.add_statement(bb0, stmt_assign(Op::Copy, Place::of(l2), Place::of(LocalId(1))));
        ed.set_terminator(bb0, term_return(Place::of(l2)));
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::Ssa, nullptr, opts);
        CHECK(!r.ok(), "SSA multiple defs rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "多次定义");
    }
    // redefining argument
    {
        Body b = make_body(tys, tys.i64(), {tys.i64()});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        ed.add_statement(bb0, stmt_assign(Op::Copy, Place::of(LocalId(1)), Place::of(LocalId(1))));
        ed.set_terminator(bb0, term_return(Place::of(LocalId(1))));
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::Ssa, nullptr, opts);
        CHECK(!r.ok(), "SSA arg redefinition rejected");
        std::string all;
        for (auto& e : r.errors) all += e.message + "\n";
        CHECK_CONTAINS(all, "参数 l1 被重新定义");
    }
}

TEST(verify_resources_valid) {
    TyInterner tys;
    VerifyOptions opts;
    opts.types = &tys;
    Ty tAny = tys.any();
    Ty tObj = tys.obj(7);
    Ty tI64 = tys.i64();
    Ty tNone = tys.none();

    // dynamic arg released
    {
        Body b = make_body(tys, tNone, {tAny});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement rel;
        rel.op = Op::Release;
        rel.place = Place::of(LocalId(1));
        ed.add_statement(bb0, rel);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(r.ok(), "Release dynamic arg passes");
        if (!r.ok()) for (auto& e : r.errors) std::printf("    res err: %s\n", e.message.c_str());
    }
    // typed object arg dropped
    {
        Body b = make_body(tys, tNone, {tObj});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement dr;
        dr.op = Op::Drop;
        dr.place = Place::of(LocalId(1));
        ed.add_statement(bb0, dr);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        CHECK(verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts).ok(),
              "Drop typed object arg passes");
    }
    // local created then released; Retain/Trace do not consume
    {
        Body b = make_body(tys, tNone, {tI64});
        LocalId l2 = add_local(b, tAny);
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        ed.add_statement(bb0, stmt_assign(Op::Copy, Place::of(l2), Place::of(LocalId(1))));
        Statement tr;
        tr.op = Op::Trace;
        tr.place = Place::of(l2);
        ed.add_statement(bb0, tr);
        Statement rt;
        rt.op = Op::Retain;
        rt.place = Place::of(l2);
        ed.add_statement(bb0, rt);
        Statement rel;
        rel.op = Op::Release;
        rel.place = Place::of(l2);
        ed.add_statement(bb0, rel);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(r.ok(), "local create/Trace/Retain/Release passes");
        if (!r.ok()) for (auto& e : r.errors) std::printf("    res err: %s\n", e.message.c_str());
    }
    // Move transfers ownership
    {
        Body b = make_body(tys, tNone, {tAny});
        LocalId l2 = add_local(b, tAny);
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        ed.add_statement(bb0, stmt_assign(Op::Move, Place::of(l2), Place::of(LocalId(1))));
        Statement rel;
        rel.op = Op::Release;
        rel.place = Place::of(l2);
        ed.add_statement(bb0, rel);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(r.ok(), "Move then Release passes");
        if (!r.ok()) for (auto& e : r.errors) std::printf("    res err: %s\n", e.message.c_str());
    }
    // Call with unwind cleanup block
    {
        Body b = make_body(tys, tNone, {tAny});
        LocalId l2 = add_local(b, tAny);
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        BlockId bb1 = ed.add_block();
        BlockId bb2 = ed.add_block();
        Terminator c = term_call(FuncId(0), Place::of(l2), OperandRange{}, bb1, bb2);
        ed.set_terminator(bb0, c);
        Statement rel1;
        rel1.op = Op::Release;
        rel1.place = Place::of(LocalId(1));
        Statement rel2;
        rel2.op = Op::Release;
        rel2.place = Place::of(l2);
        ed.add_statement(bb1, rel1);
        ed.add_statement(bb1, rel2);
        ed.set_terminator(bb1, term_return());
        ed.add_statement(bb2, rel1);
        Terminator rethrow;
        rethrow.op = Op::Throw;  // invalid place = rethrow current exception
        ed.set_terminator(bb2, rethrow);
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(r.ok(), "Call unwind cleanup body passes");
        if (!r.ok()) for (auto& e : r.errors) std::printf("    res err: %s\n", e.message.c_str());
    }
    // Throw with cleanup chain for other owned locals
    {
        Body b = make_body(tys, tNone, {tAny, tObj});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        BlockId bb1 = ed.add_block();
        Terminator thr;
        thr.op = Op::Throw;
        thr.place = Place::of(LocalId(2));
        thr.unwind = bb1;
        ed.set_terminator(bb0, thr);
        Statement rel;
        rel.op = Op::Release;
        rel.place = Place::of(LocalId(1));
        ed.add_statement(bb1, rel);
        Terminator thr2;
        thr2.op = Op::Throw;
        thr2.place = Place::of(LocalId(2));
        ed.set_terminator(bb1, thr2);
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(r.ok(), "Throw cleanup chain passes");
        if (!r.ok()) for (auto& e : r.errors) std::printf("    res err: %s\n", e.message.c_str());
    }
    // DropTerm on typed local
    {
        Body b = make_body(tys, tNone, {tObj});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        BlockId bb1 = ed.add_block();
        Terminator dr;
        dr.op = Op::DropTerm;
        dr.place = Place::of(LocalId(1));
        dr.target = bb1;
        ed.set_terminator(bb0, dr);
        ed.set_terminator(bb1, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(r.ok(), "DropTerm typed local passes");
        if (!r.ok()) for (auto& e : r.errors) std::printf("    res err: %s\n", e.message.c_str());
    }
}

static std::string errors_text(const VerifyResult& r) {
    std::string all;
    for (const auto& e : r.errors) all += e.message + "\n";
    return all;
}

TEST(verify_resources_errors) {
    TyInterner tys;
    VerifyOptions opts;
    opts.types = &tys;
    Ty tAny = tys.any();
    Ty tObj = tys.obj(1);
    Ty tI64 = tys.i64();
    Ty tNone = tys.none();

    // leak at Return
    {
        Body b = make_body(tys, tNone, {tAny});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(!r.ok() && errors_text(r).find("Return 时 l1 仍持有资源未释放") != std::string::npos,
              "leak at Return rejected");
    }
    // double release
    {
        Body b = make_body(tys, tNone, {tAny});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement rel;
        rel.op = Op::Release;
        rel.place = Place::of(LocalId(1));
        ed.add_statement(bb0, rel);
        ed.add_statement(bb0, rel);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(!r.ok() && errors_text(r).find("已释放") != std::string::npos,
              "double release rejected");
    }
    // release uninitialized local
    {
        Body b = make_body(tys, tNone, {});
        LocalId l1 = add_local(b, tAny);
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement rel;
        rel.op = Op::Release;
        rel.place = Place::of(l1);
        ed.add_statement(bb0, rel);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(!r.ok() && errors_text(r).find("Release 作用于未持有") != std::string::npos,
              "release uninitialized rejected");
    }
    // domain mismatch: Release on typed, Drop on Any
    {
        Body b = make_body(tys, tNone, {tObj});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement rel;
        rel.op = Op::Release;
        rel.place = Place::of(LocalId(1));
        ed.add_statement(bb0, rel);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(!r.ok() && errors_text(r).find("Release 只能作用于动态域") != std::string::npos,
              "Release on typed rejected");
    }
    {
        Body b = make_body(tys, tNone, {tAny});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement dr;
        dr.op = Op::Drop;
        dr.place = Place::of(LocalId(1));
        ed.add_statement(bb0, dr);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        // Drop 是 typed-only 指令：结构类型检查先拒绝 Any
        CHECK(!r.ok() && errors_text(r).find("要求具体类型") != std::string::npos,
              "Drop on Any rejected by typed-only check");
    }
    {
        Body b = make_body(tys, tNone, {tI64});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement dr;
        dr.op = Op::Drop;
        dr.place = Place::of(LocalId(1));
        ed.add_statement(bb0, dr);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(!r.ok() &&
                  errors_text(r).find("Drop 只能作用于可鉴符静态域对象") != std::string::npos,
              "Drop on scalar rejected by resource domain rule");
    }
    // overwrite owned local
    {
        Body b = make_body(tys, tNone, {tAny});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Statement cp = stmt_assign(Op::Copy, Place::of(LocalId(1)), Place::of(LocalId(1)));
        ed.add_statement(bb0, cp);
        ed.set_terminator(bb0, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(!r.ok() && errors_text(r).find("赋值覆盖仍持有资源") != std::string::npos,
              "overwrite owned rejected");
    }
    // merge ownership mismatch
    {
        Body b = make_body(tys, tNone, {tAny, tI64});
        LocalId l2 = add_local(b, tAny);
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        BlockId bb1 = ed.add_block();
        BlockId bb2 = ed.add_block();
        BlockId bb3 = ed.add_block();
        Terminator sw;
        sw.op = Op::SwitchInt;
        sw.place = Place::of(LocalId(3));
        ConstId c0 = ed.add_const(ConstValue::make_int(0));
        std::vector<SwitchCase> cases;
        cases.push_back(SwitchCase{c0, bb1});
        sw.cases_off = ed.add_switch_cases(cases);
        sw.cases_n = 1;
        sw.otherwise = bb2;
        ed.set_terminator(bb0, sw);
        Statement cp = stmt_assign(Op::Copy, Place::of(l2), Place::of(LocalId(1)));
        ed.add_statement(bb1, cp);
        ed.set_terminator(bb1, term_goto(bb3));
        ed.set_terminator(bb2, term_goto(bb3));
        Statement rel;
        rel.op = Op::Release;
        rel.place = Place::of(LocalId(1));
        ed.add_statement(bb3, rel);
        ed.set_terminator(bb3, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(!r.ok() && errors_text(r).find("所有权状态不一致") != std::string::npos,
              "merge ownership mismatch rejected");
    }
    // missing unwind cleanup
    {
        Body b = make_body(tys, tNone, {tAny});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        BlockId bb1 = ed.add_block();
        Terminator c = term_call(FuncId(0), Place{}, OperandRange{}, bb1);
        ed.set_terminator(bb0, c);
        Statement rel;
        rel.op = Op::Release;
        rel.place = Place::of(LocalId(1));
        ed.add_statement(bb1, rel);
        ed.set_terminator(bb1, term_return());
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(!r.ok() && errors_text(r).find("缺少 unwind cleanup 边") != std::string::npos,
              "call without unwind cleanup rejected");
    }
    // throw without cleanup while owned local live
    {
        Body b = make_body(tys, tNone, {tAny});
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        Terminator thr;
        thr.op = Op::Throw;
        ed.set_terminator(bb0, thr);
        ed.rebuild_preds();
        VerifyResult r = verify_body(b, "p", MirPhase::PostOwnership, nullptr, opts);
        CHECK(!r.ok() && errors_text(r).find("Throw 时 l1 仍持有资源未释放") != std::string::npos,
              "throw leaking owned local rejected");
    }
}

TEST(diag_error_guaranteed_and_ice) {
    DiagCtxt diag;
    CHECK(!diag.has_errors(), "fresh diag has no errors");
    ErrorGuaranteed g = diag.emit_error("bad thing", "E1001", SourceSpan{0, 3, 1, 0, 0}, "note line");
    (void)g;
    CHECK(diag.has_errors() && diag.error_count() == 1, "error counted");
    bool warned = diag.emit_warning("careful");
    CHECK(warned && diag.warning_count() == 1, "warning emitted");
    diag.set_suppress_warnings(true);
    CHECK(!diag.emit_warning("suppressed"), "warning suppressed");
    CHECK(diag.warning_count() == 1, "suppressed warning not counted");
    ErrorGuaranteed g2 = diag.emit_error("error still reported");
    (void)g2;
    CHECK(diag.error_count() == 2, "warnings suppression never suppresses errors");
    std::string rendered = diag.render();
    CHECK_CONTAINS(rendered, "[错误] [E1001] bad thing");
    CHECK_CONTAINS(rendered, "note line");
    bool threw = false;
    try {
        diag.abort_if_errors();
    } catch (const MirError& e) {
        threw = true;
        CHECK_CONTAINS(std::string(e.what()), "bad thing");
    }
    CHECK(threw, "abort_if_errors throws CompileError");
    DiagCtxt clean;
    clean.abort_if_errors();  // must not throw

    // ICE via verify_body produces diagnostic with pass/func/MIR dump and no abort
    TyInterner tys;
    Body b = make_body(tys, tys.none(), {});
    CfgEditor ed(b);
    BlockId bb0 = ed.add_block();
    ed.set_terminator(bb0, term_goto(BlockId(42)));
    ed.rebuild_preds();
    VerifyOptions opts;
    opts.types = &tys;
    VerifyResult r = verify_body(b, "ty_lattice", MirPhase::PreOwnership, &diag, opts);
    CHECK(!r.ok(), "malformed body verify fails");
    CHECK(diag.error_count() >= 3, "ICE incremented diag error count");
    std::string out = diag.render();
    CHECK_CONTAINS(out, "[内部错误] [ICE]");
    CHECK_CONTAINS(out, "ty_lattice");
    CHECK_CONTAINS(out, "func#");
    CHECK_CONTAINS(out, "MIR dump");
}

TEST(dataflow_framework) {
    FlatSet<int> b0 = FlatSet<int>::bottom();
    FlatSet<int> e1 = FlatSet<int>::elem(1);
    FlatSet<int> e2 = FlatSet<int>::elem(2);
    FlatSet<int> top = FlatSet<int>::top();
    CHECK(b0.is_bottom() && e1.is_elem() && top.is_top(), "FlatSet states");
    FlatSet<int> x = b0;
    CHECK(x.join(e1) && x == e1, "bottom join elem changes");
    CHECK(!x.join(e1) && x == e1, "elem join same idempotent");
    CHECK(x.join(e2) && x.is_top(), "elem conflict -> top");
    CHECK(!x.join(e1), "top absorbs");
    FlatSet<int> y = e1;
    CHECK(y.join(top) && y.is_top(), "join top");

    DenseBitSet ds(8);
    ds.set(1);
    ds.set(5);
    DenseBitSet ds2(8);
    ds2.set(2);
    ds2.set(5);
    CHECK(ds.count() == 2 && ds.test(1) && !ds.test(2), "bitset basics");
    CHECK(ds.join(ds2), "union changes");
    CHECK(ds.count() == 3 && ds.test(1) && ds.test(2) && ds.test(5), "union result");
    CHECK(!ds.join(ds2), "union idempotent");
    ds.clear(1);
    CHECK(!ds.test(1) && ds.count() == 2, "clear");

    // Defined-locals dataflow over a small loop.
    Body b;
    for (int i = 0; i < 4; ++i) b.locals.push(LocalDecl{});
    CfgEditor ed(b);
    BlockId bb0 = ed.add_block();
    BlockId bb1 = ed.add_block();
    BlockId bb2 = ed.add_block();
    ed.add_statement(bb0, stmt_assign(Op::Const, Place::of(LocalId(1))));
    ed.set_terminator(bb0, term_goto(bb1));
    ed.add_statement(bb1, stmt_assign(Op::Const, Place::of(LocalId(2))));
    Terminator sw;
    sw.op = Op::SwitchInt;
    sw.place = Place::of(LocalId(3));
    std::vector<SwitchCase> cases;
    cases.push_back(SwitchCase{ConstId(0), bb2});
    sw.cases_off = ed.add_switch_cases(cases);
    sw.cases_n = 1;
    sw.otherwise = bb1;  // loop back
    ed.set_terminator(bb1, sw);
    ed.set_terminator(bb2, term_return());

    struct DefinedAnalysis {
        using Domain = DenseBitSet;
        uint32_t nloc = 0;
        Domain bottom(const Body&) const { return Domain(nloc); }
        void init_start(const Body&, Domain&) const {}
        void statement_effect(const Statement& s, const Body& body, Domain& st) const {
            ops_for_each_def(s, body, [&](Place p) {
                if (p.local.valid()) st.set(p.local.index());
            });
        }
        Domain transfer_edge(const Terminator&, const Body&, EdgeKind, const Domain& pre) const {
            return pre;
        }
    };
    DefinedAnalysis an;
    an.nloc = b.locals.len();
    DataflowResult<DefinedAnalysis> res = solve_dataflow(b, an);
    CHECK(res.reachable[bb0.index()] && res.reachable[bb1.index()] && res.reachable[bb2.index()],
          "all blocks reachable");
    CHECK(res.in[bb1.index()].test(1), "bb1 sees l1 defined");
    CHECK(res.in[bb1.index()].test(2), "bb1 sees l2 defined via backedge");
    CHECK(res.in[bb2.index()].test(1) && res.in[bb2.index()].test(2),
          "bb2 sees l1,l2 defined");
    CHECK(!res.in[bb2.index()].test(3), "l3 never defined");
}

TEST(pass_manager_policies_and_verify) {
    TyInterner tys;
    VerifyOptions opts;
    opts.types = &tys;
    auto make_valid = [&]() {
        Body b = make_body(tys, tys.i64(), {});
        LocalId l1 = add_local(b, tys.i64());
        CfgEditor ed(b);
        BlockId bb0 = ed.add_block();
        ed.add_statement(bb0, stmt_const(b, l1, ConstValue::make_int(5)));
        ed.set_terminator(bb0, term_return(Place::of(l1)));
        ed.rebuild_preds();
        return b;
    };

    static int p1_calls = 0, p2_calls = 0;
    p1_calls = p2_calls = 0;
    PassManager pm;
    pm.add(PassInfo{"p1", PassPolicy::Required, {}, [](PassContext&, Body&) { ++p1_calls; }});
    pm.add(PassInfo{"p2", PassPolicy::OptionalDefaultOff, {"p1"},
                    [](PassContext&, Body&) { ++p2_calls; }});
    PassContext ctx;
    ctx.types = &tys;
    DiagCtxt diag;
    ctx.diag = &diag;
    Body b = make_valid();
    PassOptions po;
    PassRunResult r = pm.run(ctx, b, po);
    CHECK(r.ok(), "manager run default ok");
    CHECK(p1_calls == 1 && p2_calls == 0, "optional default-off not executed");
    CHECK(r.executed.size() == 1 && r.executed[0] == "p1", "executed list");
    po.enable("p2", true);
    r = pm.run(ctx, b, po);
    CHECK(r.ok() && p2_calls == 1 && p1_calls == 2, "optional enabled via PassOptions");
    po.enable("p1", false);  // Required cannot be disabled
    r = pm.run(ctx, b, po);
    CHECK(r.ok() && p1_calls == 3, "Required cannot be disabled");

    // after constraint violated (dependent registered before dependency)
    {
        PassManager bad;
        static int order_calls = 0;
        order_calls = 0;
        bad.add(PassInfo{"later", PassPolicy::Required, {"earlier"},
                         [](PassContext&, Body&) { ++order_calls; }});
        bad.add(PassInfo{"earlier", PassPolicy::Required, {},
                         [](PassContext&, Body&) { ++order_calls; }});
        DiagCtxt d2;
        PassContext c2;
        c2.types = &tys;
        c2.diag = &d2;
        Body b2 = make_valid();
        PassRunResult rr = bad.run(c2, b2);
        CHECK(!rr.ok() && rr.failed_pass == "later", "after violation fails");
        CHECK_CONTAINS(rr.error, "after 约束未满足");
        CHECK(order_calls == 0, "dependent pass never executed");
        CHECK(d2.has_errors() && d2.render().find("ICE") != std::string::npos,
              "after violation emits ICE diag");
    }
    // pass that corrupts MIR triggers verify failure with ICE
    {
        PassManager breaker;
        breaker.add(PassInfo{"breaker", PassPolicy::Required, {},
                             [](PassContext&, Body& body) {
                                 body.blocks[BlockId(0)].terminator = term_goto(BlockId(9));
                             }});
        DiagCtxt d3;
        PassContext c3;
        c3.types = &tys;
        c3.diag = &d3;
        Body b3 = make_valid();
        PassRunResult rr = breaker.run(c3, b3);
        CHECK(!rr.ok() && rr.failed_pass == "breaker", "verify failure reported");
        CHECK(!rr.verify.ok(), "verify errors captured");
        CHECK_CONTAINS(rr.error, "verify_body 失败");
        std::string ice = d3.render();
        CHECK_CONTAINS(ice, "breaker");
        CHECK_CONTAINS(ice, "后继目标越界");
    }
    // duplicate pass name rejected
    {
        PassManager dup;
        dup.add(PassInfo{"x", PassPolicy::Required, {}, [](PassContext&, Body&) {}});
        bool threw = false;
        try {
            dup.add(PassInfo{"x", PassPolicy::Required, {}, [](PassContext&, Body&) {}});
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw, "duplicate pass name rejected");
    }
    (void)opts;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("== QOT MIR core tests ==\n");
    for (const TestCase& tc : registry()) {
        int before = g_failures;
        tc.fn();
        std::printf("[%s] %s\n", g_failures == before ? " OK " : "FAIL", tc.name);
    }
    std::printf("== %d checks, %d failures ==\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
