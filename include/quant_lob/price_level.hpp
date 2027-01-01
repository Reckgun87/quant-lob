#pragma once

#include "order.hpp"
#include "memory_pool.hpp"
#include <cstdint>
#include <atomic>
#include <memory>

namespace quant_lob {

// A single price level in the order book.
// Maintains a doubly-linked list of orders at the same price (FIFO).
// All operations are O(1) — no iteration required for insert/cancel.
class PriceLevel final {
public:
    using Allocator = PoolAllocator<Order>;

    explicit PriceLevel(uint64_t price, Allocator alloc = {})
        : price_(price), alloc_(alloc), head_(nullptr), tail_(nullptr), order_count_(0) {}

    ~PriceLevel() {
        // Clean up any remaining orders (should be empty in normal operation)
        while (head_) {
            Order* next = head_->next;
            alloc_.destroy(head_);
            alloc_.deallocate(head_, sizeof(Order));
            head_ = next;
        }
    }

    PriceLevel(const PriceLevel&) = delete;
    PriceLevel& operator=(const PriceLevel&) = delete;
    PriceLevel(PriceLevel&&) = delete;
    PriceLevel& operator=(PriceLevel&&) = delete;

    [[nodiscard]] uint64_t price() const noexcept { return price_; }
    [[nodiscard]] uint64_t order_count() const noexcept { return order_count_; }
    [[nodiscard]] bool empty() const noexcept { return head_ == nullptr; }
    [[nodiscard]] Order* front() noexcept { return head_; }
    [[nodiscard]] const Order* front() const noexcept { return head_; }
    [[nodiscard]] Order* back() noexcept { return tail_; }

    // Add order to tail (FIFO within price level) — O(1)
    Order* push_back(Order* order) noexcept {
        order->prev = tail_;
        order->next = nullptr;
        if (tail_) {
            tail_->next = order;
            tail_ = order;
        } else {
            head_ = tail_ = order;
        }
        ++order_count_;
        return order;
    }

    // Remove specific order from this level — O(1)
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
    }

    // Pop from head (oldest order) — O(1)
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
        }
        return order;
    }

    // Allocate and construct a new order in our pool
    template<typename... Args>
    Order* emplace(Args&&... args) {
        // C++23 polymorphic_allocator: allocate takes only size
        Order* order = alloc_.allocate(1);
        try {
            std::construct_at(order, std::forward<Args>(args)...);
        } catch (...) {
            alloc_.deallocate(order, 1);
            throw;
        }
        return push_back(order);
    }

    // Destroy and deallocate an order
    void destroy(Order* order) noexcept {
        std::destroy_at(order);
        alloc_.deallocate(order, 1);
    }

private:
    const uint64_t price_;
    Allocator alloc_;
    Order* head_;
    Order* tail_;
    uint64_t order_count_;
};

} // namespace quant_lob