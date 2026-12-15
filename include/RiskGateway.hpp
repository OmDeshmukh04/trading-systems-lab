#pragma once
#include "OrderBook.hpp"
#include "Json.hpp"
#include <map>

namespace quant {
struct RiskLimits {
    std::uint32_t maxOrderQuantity{10};
    std::int64_t maxAbsolutePosition{20};
    std::int64_t maxOrderNotionalTicks{1'000'000};
};
enum class RiskDecision { Approved, InvalidOrder, DuplicateId, StaleMarket, KillSwitch, OrderSize, Notional, Position };
const char* toString(RiskDecision decision);

struct Fill {
    std::uint64_t executionId{};
    std::uint64_t orderId{};
    std::int64_t priceTicks{};
    std::uint32_t quantity{};
    bool operator==(const Fill&) const = default;
};

// One instrument and one session. Reservations survive until a fill or definitive cancel acknowledgement.
class RiskGateway {
public:
    explicit RiskGateway(RiskLimits limits = {});
    RiskDecision reserve(Order order);
    bool requestCancel(std::uint64_t id);
    bool acknowledgeCancel(std::uint64_t id);
    bool applyFill(Fill fill);
    void setMarketHealthy(bool healthy) { healthy_ = healthy; }
    void setKillSwitch(bool enabled) { killed_ = enabled; }
    bool hasOrder(std::uint64_t id) const { return orders_.contains(id); }
    std::vector<Order> outstanding() const;
    std::int64_t position() const { return position_; }
    std::int64_t cashTicks() const { return cashTicks_; }
    std::int64_t reservedBuys() const;
    std::int64_t reservedSells() const;
    Json snapshot() const;
    void restore(const Json& state);
private:
    struct Reserved { Order order; bool cancelPending{}; };
    RiskLimits limits_;
    std::map<std::uint64_t, Reserved> orders_;
    std::map<std::uint64_t, Fill> appliedFills_;
    std::int64_t position_{};
    std::int64_t cashTicks_{};
    bool healthy_{};
    bool killed_{};
};
}
