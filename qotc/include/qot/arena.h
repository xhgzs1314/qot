// 编译器会话级 Arena（Rust TypedArena/DroplessArena 风格）：
// 4KB 起倍增到 2MB 上限的 bump 分配，编译结束整块释放。
// 只用于编译器自身短生命周期数据，不是 QOT 运行时对象生命周期模型。
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace qotc {

class QotArena {
public:
    explicit QotArena(size_t start_chunk = 4096, size_t max_chunk = 2 * 1024 * 1024)
        : start_chunk_(start_chunk), max_chunk_(max_chunk), next_chunk_(start_chunk) {}

    QotArena(const QotArena&) = delete;
    QotArena& operator=(const QotArena&) = delete;

    QotArena(QotArena&& other) noexcept { swap(other); }
    QotArena& operator=(QotArena&& other) noexcept {
        if (this != &other) {
            reset();
            swap(other);
        }
        return *this;
    }

    ~QotArena() { reset(); }

    void* alloc_bytes(size_t size, size_t align = alignof(std::max_align_t)) {
        if (size == 0) size = 1;
        if (align == 0) align = 1;
        // align 必须是 2 的幂
        if ((align & (align - 1)) != 0) return nullptr;
        for (;;) {
            if (!chunks_.empty()) {
                Chunk& c = chunks_.back();
                uintptr_t base = reinterpret_cast<uintptr_t>(c.mem);
                uintptr_t cur = base + c.used;
                uintptr_t aligned = (cur + align - 1) & ~(static_cast<uintptr_t>(align) - 1);
                size_t pad = static_cast<size_t>(aligned - cur);
                if (pad <= c.cap && size <= c.cap - c.used - pad) {
                    c.used += pad + size;
                    return reinterpret_cast<void*>(aligned);
                }
            }
            if (!add_chunk(size + align)) return nullptr;
        }
    }

    template <class T, class... Args>
    T* alloc(Args&&... args) {
        static_assert(std::is_trivially_destructible<T>::value,
                      "QotArena does not run destructors; use for trivial session data only");
        void* p = alloc_bytes(sizeof(T), alignof(T));
        if (!p) return nullptr;
        return new (p) T(std::forward<Args>(args)...);
    }

    template <class T>
    T* alloc_array(size_t n) {
        static_assert(std::is_trivially_destructible<T>::value,
                      "QotArena does not run destructors");
        if (n == 0) return nullptr;
        if (n > (~size_t(0)) / sizeof(T)) return nullptr;
        void* p = alloc_bytes(n * sizeof(T), alignof(T));
        if (!p) return nullptr;
        return static_cast<T*>(p);
    }

    // 释放全部 chunk，回到初始状态（整块释放，不做逐对象析构）。
    void reset() {
        for (Chunk& c : chunks_) std::free(c.mem);
        chunks_.clear();
        total_bytes_ = 0;
        next_chunk_ = start_chunk_;
    }

    size_t bytes_in_chunks() const { return total_bytes_; }
    size_t chunk_count() const { return chunks_.size(); }
    size_t max_chunk() const { return max_chunk_; }
    size_t next_chunk_size() const { return next_chunk_; }

private:
    struct Chunk {
        char* mem = nullptr;
        size_t cap = 0;
        size_t used = 0;
    };

    bool add_chunk(size_t need) {
        size_t want = next_chunk_;
        if (want < need) want = need;
        if (want > max_chunk_ && need <= max_chunk_ + start_chunk_) {
            want = max_chunk_;
        }
        // 大块单次请求（> max_chunk）用恰好大小的独立 chunk
        if (need > want) want = need;
        char* mem = static_cast<char*>(std::malloc(want));
        if (!mem) return false;
        chunks_.push_back(Chunk{mem, want, 0});
        total_bytes_ += want;
        if (next_chunk_ < max_chunk_) {
            size_t next = next_chunk_ * 2;
            next_chunk_ = (next > max_chunk_) ? max_chunk_ : next;
        }
        return true;
    }

    void swap(QotArena& o) noexcept {
        chunks_.swap(o.chunks_);
        std::swap(start_chunk_, o.start_chunk_);
        std::swap(max_chunk_, o.max_chunk_);
        std::swap(next_chunk_, o.next_chunk_);
        std::swap(total_bytes_, o.total_bytes_);
    }

    std::vector<Chunk> chunks_;
    size_t start_chunk_ = 4096;
    size_t max_chunk_ = 2 * 1024 * 1024;
    size_t next_chunk_ = 4096;
    size_t total_bytes_ = 0;
};

}  // namespace qotc
