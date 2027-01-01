#pragma once

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <new>

namespace quant_lob {

// Fixed-size block pool backed by std::pmr::memory_resource.
// The arena is allocated once at construction; allocate() pops from an
// intrusive free list and deallocate() pushes back. No system allocator calls
// happen after construction.
//
// Not thread-safe by design: it is owned by the single matching-engine thread.
class BlockPool final : public std::pmr::memory_resource {
public:
    BlockPool(std::size_t block_size, std::size_t block_count)
        : block_size_(align_up(block_size, alignof(std::max_align_t))),
          block_count_(block_count),
          arena_(::operator new(block_size_ * block_count_,
                               std::align_val_t{alignof(std::max_align_t)})),
          free_list_(static_cast<char*>(arena_)),
          free_count_(block_count_) {
        char* curr = free_list_;
        for (std::size_t i = 1; i < block_count_; ++i) {
            char* next = curr + block_size_;
            *reinterpret_cast<char**>(curr) = next;
            curr = next;
        }
        *reinterpret_cast<char**>(curr) = nullptr;
    }

    ~BlockPool() override {
        ::operator delete(arena_, std::align_val_t{alignof(std::max_align_t)});
    }

    BlockPool(const BlockPool&) = delete;
    BlockPool& operator=(const BlockPool&) = delete;
    BlockPool(BlockPool&&) = delete;
    BlockPool& operator=(BlockPool&&) = delete;

    [[nodiscard]] std::size_t free_blocks() const noexcept { return free_count_; }
    [[nodiscard]] std::size_t total_blocks() const noexcept { return block_count_; }
    [[nodiscard]] std::size_t used_blocks() const noexcept { return block_count_ - free_count_; }
    [[nodiscard]] std::size_t block_size() const noexcept { return block_size_; }

protected:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override {
        if (bytes > block_size_ || alignment > alignof(std::max_align_t) || !free_list_) {
            throw std::bad_alloc{};
        }
        void* block = free_list_;
        free_list_ = *reinterpret_cast<char**>(free_list_);
        --free_count_;
        return block;
    }

    void do_deallocate(void* ptr, std::size_t, std::size_t) override {
        if (!ptr) return;
        *reinterpret_cast<char**>(ptr) = free_list_;
        free_list_ = static_cast<char*>(ptr);
        ++free_count_;
    }

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
        return this == &other;
    }

private:
    static constexpr std::size_t align_up(std::size_t n, std::size_t align) noexcept {
        return (n + align - 1) & ~(align - 1);
    }

    const std::size_t block_size_;
    const std::size_t block_count_;
    void* const arena_;
    char* free_list_;
    std::size_t free_count_;
};

template <typename T>
using PoolAllocator = std::pmr::polymorphic_allocator<T>;

// Convenience alias for order-sized blocks.
using OrderPool = BlockPool;

}  // namespace quant_lob
