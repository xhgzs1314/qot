#!/usr/bin/env python3
"""Generate QOT-MIR opcode enums, metadata and place/successor walkers from
qotc/include/qot/ops.def — the single source of truth for MIR opcodes.

Usage:
  python qotc/tools/gen_qot_ops.py          # write generated files
  python qotc/tools/gen_qot_ops.py --check  # fail if generated files are stale
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
QOTC = os.path.dirname(HERE)
ROOT = os.path.dirname(QOTC)
DEF_PATH = os.path.join(QOTC, "include", "qot", "ops.def")
HEADER_PATH = os.path.join(QOTC, "include", "qot", "ops_gen.h")
VISIT_PATH = os.path.join(QOTC, "include", "qot", "ops_visit.h")
SRC_PATH = os.path.join(QOTC, "src", "ops_gen.cpp")

EFFECT_ORDER = [
    "rc_retain", "rc_release", "rc_trace", "drop_value", "move_src",
    "alloc", "arith", "cast", "load", "store", "guard", "set_disc",
    "arena_push", "arena_reset", "call", "may_throw", "may_unwind",
    "throw", "return_", "unreachable",
]
EFFECT_NAMES = {e: "RES_" + e.upper() for e in EFFECT_ORDER}
EFFECT_BITS = {e: (1 << i) for i, e in enumerate(EFFECT_ORDER)}

TARGET_BITS = {
    "target": ("TB_TARGET", 1 << 0),
    "unwind": ("TB_UNWIND", 1 << 1),
    "cases": ("TB_CASES", 1 << 2),
    "otherwise": ("TB_OTHERWISE", 1 << 3),
}
TARGET_ORDER = ["target", "unwind", "cases", "otherwise"]
TARGET_ROLE_FIELD = {
    "target": "t.target",
    "unwind": "t.unwind",
    "cases": "t.cases",
    "otherwise": "t.otherwise",
}
STMT_ROLES = {"place", "delegate"}
RVALUE_ROLES = {"dst", "a", "b", "operands"}
TERM_ROLES = {"place", "operands"}
REQUIRED_FIELDS = ["defs", "uses", "escapes", "targets", "any", "effects", "lower"]
NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")


def fail(msg):
    raise SystemExit("gen_qot_ops.py: " + msg)


def parse():
    ops = []
    seen = set()
    with open(DEF_PATH, encoding="utf-8") as f:
        lines = f.read().splitlines()
    for lineno, raw in enumerate(lines, 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = [p.strip() for p in line.split("|")]
        if len(parts) < 3:
            fail("line %d: expected 'name | category | key=value ; ...'" % lineno)
        name, cat = parts[0], parts[1]
        if not NAME_RE.match(name):
            fail("line %d: bad op name %r" % (lineno, name))
        if name in seen:
            fail("line %d: duplicate op name %r" % (lineno, name))
        seen.add(name)
        if cat not in ("stmt", "rvalue", "term"):
            fail("line %d: bad category %r" % (lineno, cat))
        fields = {}
        for item in "|".join(parts[2:]).split(";"):
            item = item.strip()
            if not item:
                continue
            if "=" not in item:
                fail("line %d: field without '=': %r" % (lineno, item))
            k, v = item.split("=", 1)
            k, v = k.strip(), v.strip()
            if k in fields:
                fail("line %d: duplicate field %r" % (lineno, k))
            fields[k] = v
        for k in REQUIRED_FIELDS:
            if k not in fields:
                fail("line %d: missing field %r" % (lineno, k))
        unknown = set(fields) - set(REQUIRED_FIELDS)
        if unknown:
            fail("line %d: unknown fields %s" % (lineno, sorted(unknown)))
        op = {
            "name": name, "cat": cat, "lineno": lineno,
            "defs": [x.strip() for x in fields["defs"].split(",") if x.strip()],
            "uses": [x.strip() for x in fields["uses"].split(",") if x.strip()],
            "escapes": [x.strip() for x in fields["escapes"].split(",") if x.strip()],
            "targets": [],
            "any": fields["any"].strip(),
            "effects": [x.strip() for x in fields["effects"].split(",") if x.strip()],
            "lower": fields["lower"].strip(),
            "delegate": False,
        }
        if "delegate" in op["effects"]:
            if name != "Assign":
                fail("line %d: effects=delegate is reserved for Assign" % lineno)
            op["effects"] = [e for e in op["effects"] if e != "delegate"]
            op["delegate"] = True
        allowed_roles = {"stmt": STMT_ROLES, "rvalue": RVALUE_ROLES, "term": TERM_ROLES}[cat]
        for role_key in ("defs", "uses", "escapes"):
            for r in op[role_key]:
                if r not in allowed_roles:
                    fail("line %d: role %r not valid for %s ops" % (lineno, r, cat))
        if "delegate" in op["defs"] + op["uses"] + op["escapes"]:
            if name != "Assign":
                fail("line %d: role 'delegate' is reserved for Assign" % lineno)
        if op["any"] not in ("ok", "typed"):
            fail("line %d: bad any=%r (want ok|typed)" % (lineno, op["any"]))
        if cat != "term" and fields["targets"].strip():
            fail("line %d: non-terminator op must have empty targets" % lineno)
        if cat == "term":
            for tok in [x.strip() for x in fields["targets"].split(",") if x.strip()]:
                opt = tok.endswith("?")
                base = tok[:-1] if opt else tok
                if base not in TARGET_BITS:
                    fail("line %d: bad target field %r" % (lineno, tok))
                if base in [t[0] for t in op["targets"]]:
                    fail("line %d: duplicate target field %r" % (lineno, base))
                op["targets"].append((base, opt))
        for e in op["effects"]:
            if e not in EFFECT_NAMES:
                fail("line %d: unknown effect %r" % (lineno, e))
        if not NAME_RE.match(op["lower"]):
            fail("line %d: bad lower hook %r" % (lineno, op["lower"]))
        ops.append(op)
    if not ops:
        fail("no ops parsed")
    return ops


def emit_place_calls(roles, cat, kind, out_lines):
    """Return C++ statements (lines) for visiting places of one role kind."""
    if "delegate" in roles:
        out_lines.append("ops_rvalue_for_each_%s(s, b, std::forward<F>(f));" % kind)
        return
    for r in roles:
        if cat == "stmt" and r == "place":
            out_lines.append("f(s.place);")
        elif cat == "rvalue":
            if r == "dst":
                if kind == "def":
                    out_lines.append("f(s.place);")
            elif r in ("a", "b"):
                out_lines.append("f(s.rvalue.%s);" % r)
            elif r == "operands":
                out_lines.append(
                    "if (s.rvalue.operands.off <= b.operand_pool.size() && "
                    "s.rvalue.operands.n <= b.operand_pool.size() - s.rvalue.operands.off) "
                    "for (uint32_t i = 0; i < s.rvalue.operands.n; ++i) "
                    "f(b.operand_pool[s.rvalue.operands.off + i]);")
        elif cat == "term":
            if r == "place":
                out_lines.append("f(t.place);")
            elif r == "operands":
                out_lines.append(
                    "if (t.operands.off <= b.operand_pool.size() && "
                    "t.operands.n <= b.operand_pool.size() - t.operands.off) "
                    "for (uint32_t i = 0; i < t.operands.n; ++i) "
                    "f(b.operand_pool[t.operands.off + i]);")


def gen_header(ops):
    L = []
    L.append("// GENERATED by qotc/tools/gen_qot_ops.py from qotc/include/qot/ops.def.")
    L.append("// DO NOT EDIT.")
    L.append("#pragma once")
    L.append("#include <cstdint>")
    L.append("")
    L.append("namespace qotc {")
    L.append("")
    L.append("enum class Op : uint16_t {")
    for op in ops:
        L.append("    %s," % op["name"])
    L.append("    Count,")
    L.append("};")
    L.append("")
    L.append("enum class OpCategory : uint8_t { Stmt, Rvalue, Term };")
    L.append("")
    L.append("enum class LowerHook : uint8_t {")
    hooks = []
    for op in ops:
        if op["lower"] not in hooks:
            hooks.append(op["lower"])
    for h in hooks:
        L.append("    LH_%s," % h)
    L.append("    Count,")
    L.append("};")
    L.append("")
    L.append("enum ResEffect : uint32_t {")
    L.append("    RES_NONE = 0,")
    for e in EFFECT_ORDER:
        L.append("    %s = 1u << %d," % (EFFECT_NAMES[e], EFFECT_ORDER.index(e)))
    L.append("};")
    L.append("")
    L.append("enum TargetMask : uint16_t {")
    for i, t in enumerate(TARGET_ORDER):
        L.append("    %s = 1u << %d," % (TARGET_BITS[t][0], i))
    L.append("};")
    L.append("")
    L.append("struct OpInfo {")
    L.append("    const char* name;")
    L.append("    OpCategory category;")
    L.append("    LowerHook lowering;")
    L.append("    ResEffect effects;")
    L.append("    uint16_t required_targets;")
    L.append("    uint16_t optional_targets;")
    L.append("    bool allows_any;")
    L.append("    bool delegate_rvalue;")
    L.append("};")
    L.append("")
    L.append("constexpr uint32_t kOpCount = static_cast<uint32_t>(Op::Count);")
    L.append("const OpInfo& op_info(Op op);")
    L.append("const char* op_name(Op op);")
    L.append("inline bool op_is_terminator(Op op) { return op_info(op).category == OpCategory::Term; }")
    L.append("inline bool op_has_effect(Op op, ResEffect e) { return (op_info(op).effects & e) != 0; }")
    L.append("")
    L.append("}  // namespace qotc")
    L.append("")
    return "\n".join(L)


def gen_source(ops):
    L = []
    L.append("// GENERATED by qotc/tools/gen_qot_ops.py from qotc/include/qot/ops.def.")
    L.append("// DO NOT EDIT.")
    L.append('#include "qot/ops_gen.h"')
    L.append("")
    L.append("#include <cstddef>")
    L.append("")
    L.append("namespace qotc {")
    L.append("")
    L.append("static const OpInfo kOpInfo[] = {")
    for op in ops:
        effs = " | ".join("RES_" + e.upper() for e in EFFECT_ORDER if e in op["effects"]) or "RES_NONE"
        req = " | ".join(TARGET_BITS[base][0] for base, opt in op["targets"] if not opt) or "0"
        optm = " | ".join(TARGET_BITS[base][0] for base, opt in op["targets"] if opt) or "0"
        cat = {"stmt": "OpCategory::Stmt", "rvalue": "OpCategory::Rvalue", "term": "OpCategory::Term"}[op["cat"]]
        L.append("    { \"%s\", %s, LowerHook::LH_%s, static_cast<ResEffect>(%s), %s, %s, %s, %s }," % (
            op["name"], cat, op["lower"], effs, req, optm,
            "true" if op["any"] == "ok" else "false",
            "true" if op["delegate"] else "false"))
    L.append("};")
    L.append("static_assert(sizeof(kOpInfo) / sizeof(kOpInfo[0]) == kOpCount, \"ops.def table mismatch\");")
    L.append("")
    L.append("const OpInfo& op_info(Op op) {")
    L.append("    return kOpInfo[static_cast<uint32_t>(op)];")
    L.append("}")
    L.append("")
    L.append("const char* op_name(Op op) {")
    L.append("    return kOpInfo[static_cast<uint32_t>(op)].name;")
    L.append("}")
    L.append("")
    L.append("}  // namespace qotc")
    L.append("")
    return "\n".join(L)


def gen_visit(ops):
    L = []
    L.append("// GENERATED by qotc/tools/gen_qot_ops.py from qotc/include/qot/ops.def.")
    L.append("// DO NOT EDIT. Included at the bottom of qot/mir.h (needs Statement/Terminator/Body).")
    L.append("")
    for kind, fn in (("def", "ops_for_each_def"), ("use", "ops_for_each_use"), ("escape", "ops_for_each_escape")):
        # rvalue first
        L.append("template <class F>")
        L.append("inline void ops_rvalue_for_each_%s(const Statement& s, const Body& b, F&& f) {" % kind)
        L.append("    (void)b; (void)s; (void)f;")
        L.append("    switch (s.rvalue.op) {")
        key = kind + "s"
        for op in ops:
            if op["cat"] != "rvalue":
                continue
            roles = op[key]
            if not roles:
                continue
            L.append("    case Op::%s:" % op["name"])
            body = []
            emit_place_calls(roles, "rvalue", kind, body)
            for st in body:
                L.append("        " + st)
            L.append("        break;")
        L.append("    default: break;")
        L.append("    }")
        L.append("}")
        L.append("")
        # statement
        L.append("template <class F>")
        L.append("inline void %s(const Statement& s, const Body& b, F&& f) {" % fn)
        L.append("    (void)b; (void)s; (void)f;")
        L.append("    switch (s.op) {")
        for op in ops:
            if op["cat"] != "stmt":
                continue
            roles = op[key]
            if not roles:
                continue
            L.append("    case Op::%s:" % op["name"])
            body = []
            emit_place_calls(roles, "stmt", kind, body)
            for st in body:
                L.append("        " + st)
            L.append("        break;")
        L.append("    default: break;")
        L.append("    }")
        L.append("}")
        L.append("")
        # terminator
        L.append("template <class F>")
        L.append("inline void %s(const Terminator& t, const Body& b, F&& f) {" % fn)
        L.append("    (void)b; (void)t; (void)f;")
        L.append("    switch (t.op) {")
        for op in ops:
            if op["cat"] != "term":
                continue
            roles = op[key]
            if not roles:
                continue
            L.append("    case Op::%s:" % op["name"])
            body = []
            emit_place_calls(roles, "term", kind, body)
            for st in body:
                L.append("        " + st)
            L.append("        break;")
        L.append("    default: break;")
        L.append("    }")
        L.append("}")
        L.append("")
    # successors
    L.append("template <class F>")
    L.append("inline void ops_for_each_successor(const Terminator& t, const Body& b, F&& f) {")
    L.append("    (void)b; (void)t; (void)f;")
    L.append("    switch (t.op) {")
    for op in ops:
        if op["cat"] != "term":
            continue
        specs = op["targets"]
        if not specs:
            continue
        L.append("    case Op::%s:" % op["name"])
        for base, opt in specs:
            if base == "target":
                L.append("        f(t.target, EdgeKind::Normal);")
            elif base == "unwind":
                L.append("        if (t.unwind.valid()) f(t.unwind, EdgeKind::Unwind);")
            elif base == "cases":
                L.append("        if (t.cases_off <= b.switch_cases.size() && "
                         "t.cases_n <= b.switch_cases.size() - t.cases_off) "
                         "for (uint32_t i = 0; i < t.cases_n; ++i) "
                         "f(b.switch_cases[t.cases_off + i].target, EdgeKind::Branch);")
            elif base == "otherwise":
                L.append("        f(t.otherwise, EdgeKind::Branch);")
        L.append("        break;")
    L.append("    default: break;")
    L.append("    }")
    L.append("}")
    L.append("")
    L.append("template <class F>")
    L.append("inline void ops_for_each_place(const Statement& s, const Body& b, F&& f) {")
    L.append("    ops_for_each_def(s, b, f);")
    L.append("    ops_for_each_use(s, b, f);")
    L.append("    ops_for_each_escape(s, b, f);")
    L.append("}")
    L.append("")
    L.append("template <class F>")
    L.append("inline void ops_for_each_place(const Terminator& t, const Body& b, F&& f) {")
    L.append("    ops_for_each_def(t, b, f);")
    L.append("    ops_for_each_use(t, b, f);")
    L.append("    ops_for_each_escape(t, b, f);")
    L.append("}")
    L.append("")
    return "\n".join(L)


def main():
    check = "--check" in sys.argv[1:]
    ops = parse()
    outputs = {
        HEADER_PATH: gen_header(ops),
        SRC_PATH: gen_source(ops),
        VISIT_PATH: gen_visit(ops),
    }
    stale = []
    for path, content in outputs.items():
        old = None
        if os.path.exists(path):
            with open(path, encoding="utf-8", newline="") as f:
                old = f.read()
        if old != content:
            stale.append(path)
            if not check:
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", encoding="utf-8", newline="\n") as f:
                    f.write(content)
    if check:
        if stale:
            fail("generated files are stale: " + ", ".join(os.path.relpath(p, ROOT) for p in stale))
        print("gen_qot_ops: generated files up to date (%d ops)" % len(ops))
    else:
        print("gen_qot_ops: wrote %d ops to %s" % (len(ops), ", ".join(os.path.relpath(p, ROOT) for p in outputs)))


if __name__ == "__main__":
    main()
