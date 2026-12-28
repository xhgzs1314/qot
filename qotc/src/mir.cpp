#include "qot/mir.h"

#include <sstream>

namespace qotc {

void rebuild_preds(Body& body) {
    const uint32_t n = body.blocks.len();
    body.preds.assign(n, {});
    for (uint32_t bi = 0; bi < n; ++bi) {
        BlockId bid(bi);
        const BlockData& blk = body.blocks[bid];
        ops_for_each_successor(blk.terminator, body, [&](BlockId target, EdgeKind) {
            if (!target.valid() || target.index() >= n) return;
            body.preds[target.index()].push_back(bid);
        });
    }
}

std::vector<BlockId> compute_rpo(const Body& body, std::vector<uint32_t>* rank_out) {
    const uint32_t n = body.blocks.len();
    if (rank_out) rank_out->assign(n, UINT32_MAX);
    std::vector<BlockId> rpo;
    if (n == 0) return rpo;

    std::vector<std::vector<BlockId>> succ(n);
    for (uint32_t bi = 0; bi < n; ++bi) {
        BlockId bid(bi);
        const BlockData& blk = body.blocks[bid];
        ops_for_each_successor(blk.terminator, body, [&](BlockId target, EdgeKind) {
            if (target.valid() && target.index() < n) succ[bi].push_back(target);
        });
    }

    std::vector<uint8_t> visited(n, 0);
    std::vector<BlockId> post;
    post.reserve(n);
    struct Frame {
        BlockId block;
        uint32_t next;
    };
    std::vector<Frame> stack;
    stack.push_back(Frame{Body::entry(), 0});
    visited[Body::entry().index()] = 1;
    while (!stack.empty()) {
        Frame& fr = stack.back();
        const auto& sv = succ[fr.block.index()];
        if (fr.next < sv.size()) {
            BlockId c = sv[fr.next++];
            if (!visited[c.index()]) {
                visited[c.index()] = 1;
                stack.push_back(Frame{c, 0});
            }
        } else {
            post.push_back(fr.block);
            stack.pop_back();
        }
    }
    std::reverse(post.begin(), post.end());
    rpo = std::move(post);
    if (rank_out) {
        for (uint32_t i = 0; i < rpo.size(); ++i) {
            (*rank_out)[rpo[i].index()] = i;
        }
    }
    return rpo;
}

namespace {

std::string fmt_place(const Body& body, Place p) {
    if (!p.valid()) return "_";
    std::ostringstream out;
    out << "l" << p.local.value;
    if (p.proj_len != 0) {
        out << "[";
        for (uint32_t i = 0; i < p.proj_len; ++i) {
            uint32_t idx = p.proj_off + i;
            if (idx >= body.projections.size()) {
                out << "?";
                break;
            }
            const Projection& pr = body.projections[idx];
            if (i) out << ".";
            switch (pr.kind) {
                case ProjectionKind::Field: out << "f" << pr.arg; break;
                case ProjectionKind::Index: out << "i" << pr.arg; break;
                case ProjectionKind::Downcast: out << "d" << pr.arg; break;
                case ProjectionKind::Deref: out << "*"; break;
            }
        }
        out << "]";
    }
    return out.str();
}

std::string fmt_operands(const Body& body, OperandRange r) {
    std::ostringstream out;
    out << "(";
    for (uint32_t i = 0; i < r.n; ++i) {
        if (i) out << ", ";
        uint32_t idx = r.off + i;
        if (idx >= body.operand_pool.size()) {
            out << "?";
            break;
        }
        out << fmt_place(body, body.operand_pool[idx]);
    }
    out << ")";
    return out.str();
}

std::string fmt_const(const Body& body, ConstId id) {
    if (!id.valid() || id.index() >= body.consts.len()) return "c?";
    const ConstValue& c = body.consts[id];
    std::ostringstream out;
    out << "c" << id.value << "=";
    switch (c.kind) {
        case ConstKind::Int: out << c.i; break;
        case ConstKind::Float: out << c.f; break;
        case ConstKind::Bool: out << (c.b ? "true" : "false"); break;
        case ConstKind::None: out << "none"; break;
        case ConstKind::Str: out << "\"" << c.s << "\""; break;
    }
    return out.str();
}

}  // namespace

std::string dump_body(const Body& body) {
    std::ostringstream out;
    out << "MIR dump func=" << body.func.value << " phase=" << static_cast<int>(body.phase)
        << " args=" << body.arg_count << " locals=" << body.locals.len()
        << " blocks=" << body.blocks.len() << "\n";
    for (uint32_t li = 0; li < body.locals.len(); ++li) {
        LocalId lid(li);
        const LocalDecl& d = body.locals[lid];
        out << "  l" << li << ": " << ty_to_string(d.ty)
            << (d.is_arg ? " arg" : "") << (d.is_user ? " user" : "") << "\n";
    }
    for (uint32_t bi = 0; bi < body.blocks.len(); ++bi) {
        BlockId bid(bi);
        const BlockData& blk = body.blocks[bid];
        out << "  bb" << bi << ":";
        if (bi < body.preds.size() && !body.preds[bi].empty()) {
            out << "  ; preds:";
            for (BlockId p : body.preds[bi]) out << " bb" << p.value;
        }
        out << "\n";
        for (const Statement& s : blk.statements) {
            switch (s.op) {
                case Op::Assign:
                    out << "    " << op_name(s.rvalue.op)
                        << " " << fmt_place(body, s.place);
                    if (s.rvalue.op == Op::Const) {
                        out << " " << fmt_const(body, s.rvalue.constant);
                    } else if (s.rvalue.op == Op::Aggregate || s.rvalue.op == Op::Move ||
                               s.rvalue.op == Op::Copy) {
                        if (s.rvalue.op == Op::Aggregate) {
                            out << " from" << fmt_operands(body, s.rvalue.operands);
                        } else {
                            out << " " << fmt_place(body, s.rvalue.a);
                        }
                    } else if (s.rvalue.op == Op::Store) {
                        out << " " << fmt_place(body, s.rvalue.a) << ", "
                            << fmt_place(body, s.rvalue.b);
                    } else {
                        out << " " << fmt_place(body, s.rvalue.a);
                        if (s.rvalue.b.valid()) out << ", " << fmt_place(body, s.rvalue.b);
                    }
                    break;
                case Op::SetDiscriminant:
                    out << "    SetDiscriminant " << fmt_place(body, s.place)
                        << " " << s.disc;
                    break;
                case Op::Nop:
                    out << "    Nop";
                    break;
                default:
                    out << "    " << op_name(s.op);
                    if (s.place.valid()) out << " " << fmt_place(body, s.place);
                    break;
            }
            out << "\n";
        }
        const Terminator& t = blk.terminator;
        out << "    " << op_name(t.op);
        if (t.op == Op::Goto) {
            out << " bb" << t.target.value;
        } else if (t.op == Op::SwitchInt) {
            out << " " << fmt_place(body, t.place) << " cases=[";
            for (uint32_t i = 0; i < t.cases_n; ++i) {
                uint32_t idx = t.cases_off + i;
                if (idx >= body.switch_cases.size()) break;
                if (i) out << ", ";
                const SwitchCase& sc = body.switch_cases[idx];
                out << fmt_const(body, sc.value) << "->bb" << sc.target.value;
            }
            out << "] else bb" << t.otherwise.value;
        } else if (t.op == Op::Return || t.op == Op::Throw) {
            out << " " << fmt_place(body, t.place);
            if (t.op == Op::Throw && t.unwind.valid()) out << " cleanup=bb" << t.unwind.value;
        } else if (t.op == Op::Call) {
            out << " func=" << t.callee.value << " args" << fmt_operands(body, t.operands)
                << " -> " << fmt_place(body, t.place) << " normal=bb" << t.target.value;
            if (t.unwind.valid()) out << " unwind=bb" << t.unwind.value;
        } else if (t.op == Op::DropTerm) {
            out << " " << fmt_place(body, t.place) << " -> bb" << t.target.value;
            if (t.unwind.valid()) out << " unwind=bb" << t.unwind.value;
        } else {
            if (t.place.valid()) out << " " << fmt_place(body, t.place);
        }
        out << "\n";
    }
    return out.str();
}

BlockId CfgEditor::add_block() {
    BlockData data;
    BlockId id = body_.blocks.push(std::move(data));
    body_.preds.emplace_back();
    return id;
}

void CfgEditor::set_terminator(BlockId block, Terminator term) {
    const uint32_t n = body_.blocks.len();
    Terminator& old = body_.blocks[block].terminator;
    ops_for_each_successor(old, body_, [&](BlockId target, EdgeKind) {
        if (!target.valid() || target.index() >= n || target.index() >= body_.preds.size())
            return;
        auto& pv = body_.preds[target.index()];
        auto it = std::find(pv.begin(), pv.end(), block);
        if (it != pv.end()) pv.erase(it);
    });
    old = std::move(term);
    ops_for_each_successor(old, body_, [&](BlockId target, EdgeKind) {
        if (!target.valid() || target.index() >= n) return;
        if (body_.preds.size() < n) body_.preds.resize(n);
        body_.preds[target.index()].push_back(block);
    });
}

Statement& CfgEditor::add_statement(BlockId block, Statement stmt) {
    auto& v = body_.blocks[block].statements;
    v.push_back(std::move(stmt));
    return v.back();
}

ConstId CfgEditor::add_const(ConstValue value) {
    return body_.consts.push(std::move(value));
}

OperandRange CfgEditor::add_operands(const std::vector<Place>& places) {
    OperandRange r;
    r.off = static_cast<uint32_t>(body_.operand_pool.size());
    r.n = static_cast<uint32_t>(places.size());
    body_.operand_pool.insert(body_.operand_pool.end(), places.begin(), places.end());
    return r;
}

uint32_t CfgEditor::add_switch_cases(const std::vector<SwitchCase>& cases) {
    uint32_t off = static_cast<uint32_t>(body_.switch_cases.size());
    body_.switch_cases.insert(body_.switch_cases.end(), cases.begin(), cases.end());
    return off;
}

}  // namespace qotc
