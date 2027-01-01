#include "quant_lob/self_trade_prevention.hpp"
#include "quant_lob/matching_engine.hpp"
#include <algorithm>

namespace quant_lob {

bool STPMatchingEngine::would_self_trade(const STPOrder& maker, const STPOrder& taker) const {
    // Self-trade if same account and opposite sides
    return maker.account_id == taker.account_id && maker.side != taker.side;
}

STPMatchingEngine::STPResult STPMatchingEngine::apply_stp(STPOrder& maker, STPOrder& taker, 
                                                           uint64_t& trade_qty) {
    STPConfig maker_cfg = get_stp_config(maker.account_id);
    STPConfig taker_cfg = get_stp_config(taker.account_id);
    
    // Use stricter of the two configs
    STPMode mode = (static_cast<uint8_t>(maker_cfg.mode) > static_cast<uint8_t>(taker_cfg.mode))
        ? maker_cfg.mode : taker_cfg.mode;
    
    switch (mode) {
        case STPMode::None:
            return STPResult::Continue;
            
        case STPMode::CancelMaker:
            stp_stats_.stp_cancels.fetch_add(1, std::memory_order_relaxed);
            return STPResult::CancelMaker;
            
        case STPMode::CancelTaker:
            stp_stats_.stp_cancels.fetch_add(1, std::memory_order_relaxed);
            return STPResult::CancelTaker;
            
        case STPMode::CancelBoth:
            stp_stats_.stp_cancels.fetch_add(2, std::memory_order_relaxed);
            return STPResult::CancelBoth;
            
        case STPMode::Decrement: {
            uint64_t min_qty = std::max(maker_cfg.min_quantity, taker_cfg.min_quantity);
            if (trade_qty > min_qty) {
                trade_qty = min_qty;
                stp_stats_.stp_decrements.fetch_add(1, std::memory_order_relaxed);
                return STPResult::Continue; // Trade with reduced qty
            } else {
                stp_stats_.stp_rejections.fetch_add(1, std::memory_order_relaxed);
                return STPResult::CancelBoth; // Would leave zero, cancel both
            }
        }
    }
    return STPResult::Continue;
}

uint64_t STPMatchingEngine::submit_limit_order(uint64_t client_id, uint64_t account_id,
                                               uint64_t price, uint64_t qty, Side side,
                                               uint64_t timestamp_ns, STPMode stp_mode) {
    // Check against existing orders on opposite side for STP
    // This is a simplified version - in production you'd check during matching
    
    // For now, just set STP config for this account if provided
    if (stp_mode != STPMode::None) {
        STPConfig cfg;
        cfg.mode = stp_mode;
        set_stp_config(account_id, cfg);
    }
    
    return engine_.submit_limit_order(client_id, price, qty, side, timestamp_ns);
}

uint64_t STPMatchingEngine::submit_market_order(uint64_t client_id, uint64_t account_id,
                                                uint64_t qty, Side side,
                                                uint64_t timestamp_ns, STPMode stp_mode) {
    if (stp_mode != STPMode::None) {
        STPConfig cfg;
        cfg.mode = stp_mode;
        set_stp_config(account_id, cfg);
    }
    
    return engine_.submit_market_order(client_id, qty, side, timestamp_ns);
}

} // namespace quant_lob