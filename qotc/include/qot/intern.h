// 内容 intern：相同内容返回同一稳定指针（指针等价即内容等价），
// 对应 rustc_data_structures::Interned 的语义。
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>

namespace qotc {

template <class T, class Hash = std::hash<T>, class Eq = std::equal_to<T>>
class Interner {
public:
    const T* intern(const T& value) {
        auto it = index_.find(value);
        if (it != index_.end()) {
            return &items_[it->second];
        }
        uint32_t id = static_cast<uint32_t>(items_.size());
        items_.push_back(value);
        index_.emplace(value, id);
        return &items_.back();
    }

    bool contains(const T& value) const {
        return index_.find(value) != index_.end();
    }

    // value 必须指向本 interner 返回的、仍有效的对象（或等值内容）。
    bool owns(const T* p) const {
        return p != nullptr && contains(*p);
    }

    size_t size() const { return items_.size(); }
    bool empty() const { return items_.empty(); }

private:
    std::deque<T> items_;  // deque 保证 push_back 后元素地址稳定
    std::unordered_map<T, uint32_t, Hash, Eq> index_;
};

using Symbol = std::string;
using SymbolInterner = Interner<Symbol>;

}  // namespace qotc
