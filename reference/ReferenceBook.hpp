#pragma once
#include "OrderBook.hpp"

namespace quant {
// Intentionally simple oracle: no production matching or index implementation is reused.
class ReferenceBook {
public:
    ExecutionReport submit(Order order, OrderType type = OrderType::Limit, TimeInForce tif = TimeInForce::GTC);
    bool cancel(std::uint64_t id);
    std::optional<ExecutionReport> replace(std::uint64_t id, std::int64_t price,
                                         std::uint32_t quantity, std::uint64_t timestamp);
    std::vector<Order> snapshot() const;
    std::uint64_t totalTradedQuantity() const { return traded_; }
private:
    std::vector<Order> orders_;
    std::uint64_t traded_{};
};
}
