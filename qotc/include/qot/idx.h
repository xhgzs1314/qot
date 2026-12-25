// QOT-MIR 索引基础设施：带类型的 32 位 ID 与 IndexVec。
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace qotc {

constexpr uint32_t kInvalidId = 0xFFFFFFFFu;

template <class Tag>
struct Id {
    uint32_t value = kInvalidId;

    constexpr Id() = default;
    explicit constexpr Id(uint32_t v) : value(v) {}

    static constexpr Id invalid() { return Id(); }
    constexpr bool valid() const { return value != kInvalidId; }
    constexpr uint32_t index() const { return value; }

    friend constexpr bool operator==(Id a, Id b) { return a.value == b.value; }
    friend constexpr bool operator!=(Id a, Id b) { return a.value != b.value; }
    friend constexpr bool operator<(Id a, Id b) { return a.value < b.value; }
};

struct LocalTag {};
struct BlockTag {};
struct FuncTag {};
struct ModuleTag {};
struct ConstTag {};

using LocalId = Id<LocalTag>;
using BlockId = Id<BlockTag>;
using FuncId = Id<FuncTag>;
using ModuleId = Id<ModuleTag>;
using ConstId = Id<ConstTag>;
using ClassId = uint32_t;
using FieldId = uint32_t;

template <class IdT, class T>
class IndexVec {
public:
    using value_type = T;
    using size_type = uint32_t;
    using iterator = typename std::vector<T>::iterator;
    using const_iterator = typename std::vector<T>::const_iterator;

    IndexVec() = default;

    IdT push(T v) {
        IdT id(static_cast<uint32_t>(items_.size()));
        items_.push_back(std::move(v));
        return id;
    }

    T& operator[](IdT id) {
        return items_[id.value];
    }
    const T& operator[](IdT id) const {
        return items_[id.value];
    }

    T& at(IdT id) { return items_.at(id.value); }
    const T& at(IdT id) const { return items_.at(id.value); }

    uint32_t len() const { return static_cast<uint32_t>(items_.size()); }
    uint32_t size() const { return len(); }
    bool is_empty() const { return items_.empty(); }

    void reserve(size_t n) { items_.reserve(n); }
    void resize(uint32_t n) { items_.resize(n); }
    void clear() { items_.clear(); }

    iterator begin() { return items_.begin(); }
    iterator end() { return items_.end(); }
    const_iterator begin() const { return items_.begin(); }
    const_iterator end() const { return items_.end(); }

    T* data() { return items_.data(); }
    const T* data() const { return items_.data(); }

private:
    std::vector<T> items_;
};

}  // namespace qotc
