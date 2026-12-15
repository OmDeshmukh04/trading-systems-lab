#include "RiskGateway.hpp"
#include "StateCodec.hpp"
#include <limits>
#include <stdexcept>

namespace quant {
const char* toString(RiskDecision d) {
    switch (d) {
        case RiskDecision::Approved: return "approved";
        case RiskDecision::InvalidOrder: return "invalid_order";
        case RiskDecision::DuplicateId: return "duplicate_id";
        case RiskDecision::StaleMarket: return "stale_market";
        case RiskDecision::KillSwitch: return "kill_switch";
        case RiskDecision::OrderSize: return "order_size";
        case RiskDecision::Notional: return "notional";
        case RiskDecision::Position: return "position";
    }
    return "unknown";
}

RiskGateway::RiskGateway(RiskLimits limits) : limits_(limits) {
    if (!limits.maxOrderQuantity || limits.maxAbsolutePosition <= 0 ||
        limits.maxAbsolutePosition > std::numeric_limits<std::int64_t>::max() / 4 ||
        limits.maxOrderNotionalTicks <= 0) throw std::invalid_argument("invalid risk limits");
}

std::int64_t RiskGateway::reservedBuys() const {
    std::int64_t value = 0;
    for (const auto& [id, r] : orders_) if (r.order.side == Side::Buy) value += r.order.quantity;
    return value;
}
std::int64_t RiskGateway::reservedSells() const {
    std::int64_t value = 0;
    for (const auto& [id, r] : orders_) if (r.order.side == Side::Sell) value += r.order.quantity;
    return value;
}

RiskDecision RiskGateway::reserve(Order order) {
    if (!order.id || !order.quantity || order.priceTicks <= 0 ||
        (order.side != Side::Buy && order.side != Side::Sell)) return RiskDecision::InvalidOrder;
    if (orders_.contains(order.id)) return RiskDecision::DuplicateId;
    if (killed_) return RiskDecision::KillSwitch;
    if (!healthy_) return RiskDecision::StaleMarket;
    if (order.quantity > limits_.maxOrderQuantity) return RiskDecision::OrderSize;
    if (order.priceTicks > limits_.maxOrderNotionalTicks / order.quantity) return RiskDecision::Notional;
    const auto potential = order.side == Side::Buy ? position_ + reservedBuys() + order.quantity
                                                   : position_ - reservedSells() - order.quantity;
    if (potential > limits_.maxAbsolutePosition || potential < -limits_.maxAbsolutePosition) return RiskDecision::Position;
    orders_.emplace(order.id, Reserved{order, false});
    return RiskDecision::Approved;
}

bool RiskGateway::requestCancel(std::uint64_t id) {
    const auto it = orders_.find(id);
    if (it == orders_.end()) return false;
    it->second.cancelPending = true;
    return true;
}

bool RiskGateway::acknowledgeCancel(std::uint64_t id) {
    return orders_.erase(id) != 0;
}

bool RiskGateway::applyFill(Fill fill) {
    if (!fill.executionId) throw std::invalid_argument("execution id must be positive");
    if (auto duplicate = appliedFills_.find(fill.executionId); duplicate != appliedFills_.end()) {
        if (duplicate->second != fill) throw std::invalid_argument("execution id reused with conflicting payload");
        return false;
    }
    auto it = orders_.find(fill.orderId);
    if (it == orders_.end()) throw std::invalid_argument("fill for unknown order");
    const auto& order = it->second.order;
    if (!fill.quantity || fill.quantity > order.quantity || fill.priceTicks <= 0 ||
        (order.side == Side::Buy && fill.priceTicks > order.priceTicks) ||
        (order.side == Side::Sell && fill.priceTicks < order.priceTicks)) throw std::invalid_argument("invalid fill");
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    constexpr auto min = std::numeric_limits<std::int64_t>::min();
    if (fill.priceTicks > max / fill.quantity) throw std::overflow_error("fill notional overflow");
    const auto notional = fill.priceTicks * fill.quantity;
    const auto delta = order.side == Side::Buy ? -notional : notional;
    if ((delta > 0 && cashTicks_ > max - delta) || (delta < 0 && cashTicks_ < min - delta))
        throw std::overflow_error("cash overflow");
    appliedFills_.emplace(fill.executionId, fill);
    cashTicks_ += delta;
    position_ += order.side == Side::Buy ? static_cast<std::int64_t>(fill.quantity) : -static_cast<std::int64_t>(fill.quantity);
    it->second.order.quantity -= fill.quantity;
    if (!it->second.order.quantity) orders_.erase(it);
    return true;
}

std::vector<Order> RiskGateway::outstanding() const {
    std::vector<Order> result;
    for (const auto& [id, r] : orders_) result.push_back(r.order);
    return result;
}

Json RiskGateway::snapshot() const {
    Json orders = Json::array(), fills = Json::array();
    for (const auto& [id, reserved] : orders_)
        orders.push_back({{"order",encodeOrder(reserved.order)},{"cancel_pending",reserved.cancelPending}});
    for (const auto& [id, fill] : appliedFills_) fills.push_back(encodeFill(fill));
    return {{"limits",{{"quantity",limits_.maxOrderQuantity},{"position",limits_.maxAbsolutePosition},
                       {"notional",limits_.maxOrderNotionalTicks}}},
            {"orders",orders},{"fills",fills},{"position",position_},{"cash_ticks",cashTicks_},
            {"healthy",healthy_},{"killed",killed_}};
}

void RiskGateway::restore(const Json& state) {
    const auto& limits = state.at("limits");
    RiskGateway next({static_cast<std::uint32_t>(unsignedField(limits,"quantity",UINT32_MAX)),
                      signedField(limits,"position"),signedField(limits,"notional")});
    next.position_ = signedField(state,"position");
    next.cashTicks_ = signedField(state,"cash_ticks");
    if (next.position_ > next.limits_.maxAbsolutePosition || next.position_ < -next.limits_.maxAbsolutePosition)
        throw std::invalid_argument("snapshot position exceeds limit");
    next.healthy_ = true;
    const auto& orders = state.at("orders");
    if (!orders.is_array() || orders.size() > 100000) throw std::invalid_argument("invalid reservations");
    for (const auto& value : orders) {
        const auto order = decodeOrder(value.at("order"));
        if (next.reserve(order) != RiskDecision::Approved) throw std::invalid_argument("invalid restored reservation");
        next.orders_.at(order.id).cancelPending = value.at("cancel_pending").get<bool>();
    }
    const auto& fills = state.at("fills");
    if (!fills.is_array() || fills.size() > 1000000) throw std::invalid_argument("invalid execution ledger");
    for (const auto& value : fills) {
        const auto fill = decodeFill(value);
        if (!next.appliedFills_.emplace(fill.executionId,fill).second) throw std::invalid_argument("duplicate stored execution");
    }
    next.healthy_ = state.at("healthy").get<bool>();
    next.killed_ = state.at("killed").get<bool>();
    *this = std::move(next);
}
}
