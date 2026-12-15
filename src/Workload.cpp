#include "Workload.hpp"
#include <algorithm>
#include <random>

namespace quant {
std::vector<InputEvent> makeWorkload(std::size_t count, std::uint64_t seed, bool includeInvalid) {
    std::mt19937_64 rng(seed);
    std::vector<InputEvent> result;
    result.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto choice = rng() % 100;
        InputEvent event;
        event.order = {i + 1, rng() % 2 ? Side::Buy : Side::Sell,
                       10'000 + static_cast<std::int64_t>(rng() % 65) - 32,
                       static_cast<std::uint32_t>(1 + rng() % 50), i};
        if (choice < 30) {
            event.kind = choice < 20 ? EventKind::Cancel : EventKind::Replace;
            const auto window = std::min<std::size_t>(i + 1, 256);
            event.order.id = i + 1 - rng() % window;
        } else if (choice < 40) { event.type = OrderType::Market; event.order.priceTicks = 0; }
        else if (choice < 50) event.tif = TimeInForce::IOC;
        if (includeInvalid) {
            if (i % 113 == 0) event.order.quantity = 0;
            if (i % 127 == 0) event.order.side = static_cast<Side>(99);
            if (i % 139 == 0 && i) event.order.id = i;
        }
        result.push_back(event);
    }
    return result;
}
}
