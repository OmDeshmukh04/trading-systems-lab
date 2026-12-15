#include "QuotePolicy.hpp"

#include <algorithm>
#include <numeric>

namespace quant {

std::optional<QuoteDecision> computeQuotePolicy(std::string_view strategy,
    const TopOfBookInputs& book, std::int64_t position, std::uint32_t halfSpread,
    std::uint32_t quantity, std::uint64_t firstOrderId, std::uint64_t timestamp) {
    if (book.bidPriceTicks <= 0 || book.askPriceTicks <= book.bidPriceTicks ||
        !book.bidQuantity || !book.askQuantity || !quantity || !firstOrderId ||
        firstOrderId == UINT64_MAX) return std::nullopt;

    auto fair = std::midpoint(book.bidPriceTicks, book.askPriceTicks);
    if (strategy == "microprice") {
        const auto weighted = (static_cast<long double>(book.askPriceTicks) * book.bidQuantity +
                               static_cast<long double>(book.bidPriceTicks) * book.askQuantity) /
                              (static_cast<long double>(book.bidQuantity) + book.askQuantity);
        fair += static_cast<std::int64_t>(std::clamp(weighted - static_cast<long double>(fair), -10.0L, 10.0L));
    }
    if (strategy != "midpoint")
        fair -= std::clamp(position / 4, std::int64_t{-5}, std::int64_t{5});

    const auto spread = static_cast<std::int64_t>(halfSpread);
    return QuoteDecision{fair,
        Order{firstOrderId, Side::Buy, fair - spread, quantity, timestamp},
        Order{firstOrderId + 1, Side::Sell, fair + spread, quantity, timestamp}};
}

} // namespace quant
