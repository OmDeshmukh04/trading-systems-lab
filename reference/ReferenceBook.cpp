#include "ReferenceBook.hpp"
#include <algorithm>
#include <stdexcept>

namespace quant {
ExecutionReport ReferenceBook::submit(Order incoming, OrderType type, TimeInForce tif) {
    if (!incoming.id || !incoming.quantity || (incoming.side != Side::Buy && incoming.side != Side::Sell) ||
        (type != OrderType::Limit && type != OrderType::Market) || (tif != TimeInForce::GTC && tif != TimeInForce::IOC))
        throw std::invalid_argument("invalid order");
    if ((type == OrderType::Limit && incoming.priceTicks <= 0) || (type == OrderType::Market && incoming.priceTicks != 0))
        throw std::invalid_argument("invalid price");
    if (std::any_of(orders_.begin(), orders_.end(), [&](const auto& o) { return o.id == incoming.id; }))
        throw std::invalid_argument("duplicate live id");
    ExecutionReport report;
    while (incoming.quantity) {
        auto best = orders_.end();
        for (auto it = orders_.begin(); it != orders_.end(); ++it) {
            if (it->side == incoming.side) continue;
            if (type == OrderType::Limit && ((incoming.side == Side::Buy && it->priceTicks > incoming.priceTicks) ||
                                            (incoming.side == Side::Sell && it->priceTicks < incoming.priceTicks))) continue;
            if (best == orders_.end() || (incoming.side == Side::Buy ? it->priceTicks < best->priceTicks
                                                                   : it->priceTicks > best->priceTicks)) best = it;
        }
        if (best == orders_.end()) break;
        const auto quantity = std::min(incoming.quantity, best->quantity);
        report.trades.push_back({incoming.id, best->id, best->priceTicks, quantity});
        report.filledQuantity += quantity;
        traded_ += quantity;
        incoming.quantity -= quantity;
        best->quantity -= quantity;
        if (!best->quantity) orders_.erase(best);
    }
    if (incoming.quantity) {
        if (type == OrderType::Limit && tif == TimeInForce::GTC) {
            orders_.push_back(incoming);
            report.restingQuantity = incoming.quantity;
        } else report.canceledQuantity = incoming.quantity;
    }
    return report;
}

bool ReferenceBook::cancel(std::uint64_t id) {
    const auto it = std::find_if(orders_.begin(), orders_.end(), [id](const auto& o) { return o.id == id; });
    if (it == orders_.end()) return false;
    orders_.erase(it);
    return true;
}

std::optional<ExecutionReport> ReferenceBook::replace(std::uint64_t id, std::int64_t price,
                                                    std::uint32_t quantity, std::uint64_t timestamp) {
    const auto it = std::find_if(orders_.begin(), orders_.end(), [id](const auto& o) { return o.id == id; });
    if (it == orders_.end()) return std::nullopt;
    if (price <= 0 || quantity == 0) throw std::invalid_argument("invalid replacement");
    Order replacement{id, it->side, price, quantity, timestamp};
    orders_.erase(it);
    return submit(replacement);
}

std::vector<Order> ReferenceBook::snapshot() const {
    auto result = orders_;
    std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        if (a.side != b.side) return a.side == Side::Buy;
        return a.side == Side::Buy ? a.priceTicks > b.priceTicks : a.priceTicks < b.priceTicks;
    });
    return result;
}
}
