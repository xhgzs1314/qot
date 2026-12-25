// 统一数据流框架（Rust Analysis + JoinSemiLattice + RPO-rank worklist）。
// 域只提供 bool join(const Domain&)（返回是否变化），结构上写不出"后写覆盖"。
#pragma once

#include <cstdint>
#include <functional>
#include <queue>
#include <stdexcept>
#include <utility>
#include <vector>

#include "qot/mir.h"

namespace qotc {

// 平坦格 Bottom < Elem(T) < Top。
template <class T>
struct FlatSet {
    enum class State : uint8_t { Bottom, Elem, Top };
    State state = State::Bottom;
    T value{};

    static FlatSet bottom() { return FlatSet{}; }
    static FlatSet elem(const T& v) {
        FlatSet s;
        s.state = State::Elem;
        s.value = v;
        return s;
    }
    static FlatSet top() {
        FlatSet s;
        s.state = State::Top;
        return s;
    }

    bool is_bottom() const { return state == State::Bottom; }
    bool is_elem() const { return state == State::Elem; }
    bool is_top() const { return state == State::Top; }

    bool join(const FlatSet& o) {
        if (state == State::Top) return false;
        if (o.state == State::Bottom) return false;
        if (o.state == State::Top) {
            state = State::Top;
            return true;
        }
        if (state == State::Bottom) {
            state = State::Elem;
            value = o.value;
            return true;
        }
        if (value == o.value) return false;
        state = State::Top;
        return true;
    }

    bool operator==(const FlatSet& o) const {
        if (state != o.state) return false;
        return state != State::Elem || value == o.value;
    }
    bool operator!=(const FlatSet& o) const { return !(*this == o); }
};

// 位集合（powerset 域：join = 并集）。
class DenseBitSet {
public:
    DenseBitSet() = default;
    explicit DenseBitSet(uint32_t nbits) : bits_((nbits + 63) / 64, 0) {}

    void set(uint32_t bit) {
        if (bit / 64 >= bits_.size()) bits_.resize(bit / 64 + 1, 0);
        bits_[bit / 64] |= (uint64_t(1) << (bit % 64));
    }
    void clear(uint32_t bit) {
        if (bit / 64 >= bits_.size()) return;
        bits_[bit / 64] &= ~(uint64_t(1) << (bit % 64));
    }
    bool test(uint32_t bit) const {
        if (bit / 64 >= bits_.size()) return false;
        return (bits_[bit / 64] >> (bit % 64)) & 1u;
    }
    uint32_t count() const {
        uint32_t n = 0;
        for (uint64_t w : bits_) {
            while (w) {
                w &= w - 1;
                ++n;
            }
        }
        return n;
    }

    // JoinSemiLattice::join：返回是否发生变化。
    bool join(const DenseBitSet& other) {
        if (other.bits_.size() > bits_.size()) bits_.resize(other.bits_.size(), 0);
        bool changed = false;
        for (size_t i = 0; i < other.bits_.size(); ++i) {
            uint64_t nw = bits_[i] | other.bits_[i];
            if (nw != bits_[i]) {
                bits_[i] = nw;
                changed = true;
            }
        }
        return changed;
    }

    bool operator==(const DenseBitSet& o) const { return bits_ == o.bits_; }
    bool operator!=(const DenseBitSet& o) const { return !(*this == o); }

private:
    std::vector<uint64_t> bits_;
};

/*
 * Analysis 约定（duck typing）：
 *   using Domain = D;
 *   Domain bottom(const Body&) const;
 *   void init_start(const Body&, Domain&) const;
 *   void statement_effect(const Statement&, const Body&, Domain&) const;
 *   Domain transfer_edge(const Terminator&, const Body&, EdgeKind, const Domain& pre) const;
 *
 * 框架对每个直接后继边分别调用 transfer_edge（因此 Call 的
 * normal/unwind 可以给出不同状态）；worklist 按 RPO rank 排序。
 */
template <class Analysis>
struct DataflowResult {
    using Domain = typename Analysis::Domain;
    std::vector<Domain> in;
    std::vector<uint8_t> reachable;
};

template <class Analysis>
DataflowResult<Analysis> solve_dataflow(const Body& body, const Analysis& analysis) {
    using Domain = typename Analysis::Domain;
    DataflowResult<Analysis> res;
    const uint32_t n = body.blocks.len();
    res.in.assign(n, analysis.bottom(body));
    res.reachable.assign(n, 0);
    if (n == 0) return res;

    std::vector<uint32_t> rank;
    compute_rpo(body, &rank);
    const BlockId entry = Body::entry();
    Domain start = analysis.bottom(body);
    analysis.init_start(body, start);
    res.in[entry.index()] = std::move(start);
    res.reachable[entry.index()] = 1;

    using Entry = std::pair<uint32_t, uint32_t>;  // (rank, block index)
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> work;
    std::vector<uint8_t> queued(n, 0);
    work.push(Entry{0, entry.index()});
    queued[entry.index()] = 1;

    uint64_t steps = 0;
    const uint64_t kStepLimit = 1ull << 22;
    while (!work.empty()) {
        if (++steps > kStepLimit) {
            throw MirError("数据流分析不收敛（超出迭代上限）");
        }
        Entry e = work.top();
        work.pop();
        uint32_t bi = e.second;
        queued[bi] = 0;
        BlockId bid(bi);
        const BlockData& blk = body.blocks[bid];
        Domain cur = res.in[bi];
        for (const Statement& st : blk.statements) {
            analysis.statement_effect(st, body, cur);
        }
        const Terminator& term = blk.terminator;
        ops_for_each_successor(term, body, [&](BlockId succ, EdgeKind kind) {
            if (!succ.valid() || succ.index() >= n) return;
            Domain out = analysis.transfer_edge(term, body, kind, cur);
            uint32_t si = succ.index();
            bool changed = false;
            if (!res.reachable[si]) {
                res.reachable[si] = 1;
                res.in[si] = out;
                changed = true;
            } else {
                changed = res.in[si].join(out);
            }
            if (changed && !queued[si]) {
                queued[si] = 1;
                uint32_t r = rank.empty() ? si : rank[si];
                work.push(Entry{r, si});
            }
        });
    }
    return res;
}

}  // namespace qotc
