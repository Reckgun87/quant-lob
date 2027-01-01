#pragma once

#include "order_book.hpp"
#include "matching_engine.hpp"
#include <cstdint>
#include <unordered_map>

namespace quant_lob {

// Self-Trade Prevention (STP) modes
enum class STPMode : uint8_t {
    None = 0,              // No STP - allow self-trades
    CancelMaker = 1,       // Cancel resting (maker) order
    CancelTaker = 2,       // Cancel incoming (taker) order
    CancelBoth = 3,        // Cancel both orders
    Decrement = 4          // Decrement quantities to avoid trade
};

// STP configuration per client/account
struct STPConfig {
    STPMode mode = STPMode::None;
    
    // For Decrement mode: minimum remaining quantity after decrement
    uint64_t min_quantity = 0;
};

// Extended order with STP fields
struct STPOrder {
    uint64_t order_id;
    uint64_t client_id;
    uint64_t account_id;   // For STP grouping
    STPMode stp_mode;
    
    // Original order fields (embedded)
    uint64_t price;
    uint64_t quantity;
    uint64_t remaining_qty;
    Side side;
    OrderType type;
    OrderStatus status;
    uint64_t timestamp_ns;
    
    // For doubly-linked list
    STPOrder* prev = nullptr;
    STPOrder* next = nullptr;
};

// STP-aware matching engine
class STPMatchingEngine {
public:
    explicit STPMatchingEngine(uint64_t max_price_ticks = OrderBook::DEFAULT_PRICE_TICKS,
                               PoolAllocator<Order> alloc = {})
        : engine_(max_price_ticks, alloc) {}
    
    ~STPMatchingEngine() = default;
    
    // Set STP config for an account
    void set_stp_config(uint64_t account_id, STPConfig config) {
        stp_configs_[account_id] = config;
    }
    
    // Get STP config for account (returns default if not set)
    STPConfig get_stp_config(uint64_t account_id) const {
        auto it = stp_configs_.find(account_id);
        return it != stp_configs_.end() ? it->second : STPConfig{};
    }
    
    // Submit order with STP
    // Returns order_id, or 0 if rejected
    uint64_t submit_limit_order(uint64_t client_id, uint64_t account_id,
                                uint64_t price, uint64_t qty, Side side,
                                uint64_t timestamp_ns, STPMode stp_mode = STPMode::None);
    
    uint64_t submit_market_order(uint64_t client_id, uint64_t account_id,
                                 uint64_t qty, Side side,
                                 uint64_t timestamp_ns, STPMode stp_mode = STPMode::None);
    
    bool cancel_order(uint64_t order_id) {
        return engine_.cancel_order(order_id);
    }
    
    const MatchingEngine& engine() const noexcept { return engine_; }
    MatchingEngine& engine() noexcept { return engine_; }
    
    // Statistics
    struct STPStats {
        std::atomic<uint64_t> stp_cancels{0};
        std::atomic<uint64_t> stp_decrements{0};
        std::atomic<uint64_t> stp_rejections{0};
    };
    
    const STPStats& stp_stats() const noexcept { return stp_stats_; }
    
private:
    // Check if two orders would self-trade
    bool would_self_trade(const STPOrder& maker, const STPOrder& taker) const;
    
    // Apply STP resolution
    enum class STPResult { Continue, CancelMaker, CancelTaker, CancelBoth, Decrement };
    STPResult apply_stp(STPOrder& maker, STPOrder& taker, uint64_t& trade_qty);
    
    MatchingEngine engine_;
    std::unordered_map<uint64_t, STPConfig> stp_configs_;
    STPStats stp_stats_;
};

} // namespace quant_lob