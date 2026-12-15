#pragma once

#include "OrderBook.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace quant {

struct TopOfBookInputs {
    std::int64_t bidPriceTicks{};
    std::int64_t askPriceTicks{};
    std::uint64_t bidQuantity{};
    std::uint64_t askQuantity{};
};

struct QuoteDecision {
    std::int64_t fairPriceTicks{};
    Order bid;
    Order ask;
};

// Shared, deterministic strategy policy used by the simulator and feed study.
std::optional<QuoteDecision> computeQuotePolicy(std::string_view strategy,
    const TopOfBookInputs& book, std::int64_t position, std::uint32_t halfSpread,
    std::uint32_t quantity, std::uint64_t firstOrderId, std::uint64_t timestamp);

} // namespace quant
