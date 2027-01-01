#pragma once

#include "memory_pool.hpp"
#include "order.hpp"

#include <cstdint>
#include <memory>
#include <new>

namespace quant_lob {

// One price level: a FIFO queue of orders (intrusive doubly-linked list) plus
// the aggregate resting volume at that price.
//
// push_back / remove / pop_front / volume are all O(1). The PriceLevel itself
// is allocated once from the book's level pool when a price is first touched
// and kept for the lifetime of the book (bounded by max_levels).
class PriceLevel final {
public:
    using Allocator = PoolAllocator<Order>;

    explicit PriceLevel(std::uint64_t price, Allocator alloc = {})
        : price_(price), alloc_(alloc) {}

    ~PriceLevel() {
        // Normally empty; destroy any leftovers when the book is torn down.
        while (head_) {
            Order* next = head_->next;
            std::destroy_at(head_);
            alloc_.deallocate(head_, 1);
            head_ = next;
        }
    }

    PriceLevel(const PriceLevel&) = delete;
    PriceLevel& operator=(const PriceLevel&) = delete;
    PriceLevel(PriceLevel&&) = delete;
    PriceLevel& operator=(PriceLevel&&) = delete;

    [[nodiscard]] std::uint64_t price() const noexcept { return price_; }
    [[nodiscard]] std::uint64_t order_count() const noexcept { return order_count_; }
    [[nodiscard]] std::uint64_t volume() const noexcept { return volume_; }
    [[nodiscard]] bool empty() const noexcept { return head_ == nullptr; }
    [[nodiscard]] Order* front() noexcept { return head_; }
    [[nodiscard]] const Order* front() const noexcept { return head_; }
    [[nodiscard]] Order* back() noexcept { return tail_; }

    // Append to the tail (time priority) and update aggregate volume.
    Order* push_back(Order* order) noexcept {
        order->prev = tail_;
        order->next = nullptr;
        if (tail_) {
            tail_->next = order;
        } else {
            head_ = order;
        }
        tail_ = order;
        ++order_count_;
        volume_ += order->remaining_qty;
        return order;
    }

    // Unlink an order that is leaving the book (cancel, replace or full fill
    // of the last resting order handled by caller via reduce_volume).
    void remove(Order* order) noexcept {
        if (order->prev) {
            order->prev->next = order->next;
        } else {
            head_ = order->next;
        }
        if (order->next) {
            order->next->prev = order->prev;
        } else {
            tail_ = order->prev;
        }
        order->prev = order->next = nullptr;
        --order_count_;
        volume_ -= order->remaining_qty;
    }

    // Oldest order (FIFO head), unlinked. Its remaining quantity is assumed to
    // have been traded already; use reduce_volume for the trade itself.
    Order* pop_front() noexcept {
        Order* order = head_;
        if (order) {
            head_ = order->next;
            if (head_) {
                head_->prev = nullptr;
            } else {
                tail_ = nullptr;
            }
            order->prev = order->next = nullptr;
            --order_count_;
            volume_ -= order->remaining_qty;
        }
        return order;
    }

    // Account for traded quantity on resting orders at this level.
    void reduce_volume(std::uint64_t qty) noexcept {
        if (qty >= volume_) {
            volume_ = 0;
        } else {
            volume_ -= qty;
        }
    }

    // Allocate and construct an order from the shared order pool, then append.
    template <typename... Args>
    Order* emplace(Args&&... args) {
        Order* order = alloc_.allocate(1);
        try {
            std::construct_at(order, static_cast<Args&&>(args)...);
        } catch (...) {
            alloc_.deallocate(order, 1);
            throw;
        }
        return push_back(order);
    }

    void destroy(Order* order) noexcept {
        std::destroy_at(order);
        alloc_.deallocate(order, 1);
    }

private:
    const std::uint64_t price_;
    Allocator alloc_;
    Order* head_ = nullptr;
    Order* tail_ = nullptr;
    std::uint64_t order_count_ = 0;
    std::uint64_t volume_ = 0;
};

}  // namespace quant_lob
