#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace quant {

enum class Side {
    Buy,
    Sell,
};

enum class OrderType { Limit, Market };
enum class TimeInForce { GTC, IOC };

struct Order {
    std::uint64_t id{};
    Side side{};
    std::int64_t priceTicks{};
    std::uint32_t quantity{};
    std::uint64_t timestamp{};
    bool operator==(const Order&) const = default;
};

struct Trade {
    std::uint64_t aggressorId{};
    std::uint64_t restingId{};
    std::int64_t priceTicks{};
    std::uint32_t quantity{};
    bool operator==(const Trade&) const = default;
};

struct ExecutionReport {
    std::vector<Trade> trades;
    std::uint32_t filledQuantity{};
    std::uint32_t restingQuantity{};
    std::uint32_t canceledQuantity{};
    bool operator==(const ExecutionReport&) const = default;
};

struct Level {
    std::int64_t priceTicks{};
    std::uint64_t quantity{};
    std::size_t orderCount{};
    bool operator==(const Level&) const = default;
};

struct TopOfBook {
    std::optional<Level> bestBid;
    std::optional<Level> bestAsk;
    bool operator==(const TopOfBook&) const = default;
};

class OrderBook {
public:
    ExecutionReport submit(Order order, OrderType type = OrderType::Limit,
                           TimeInForce tif = TimeInForce::GTC);
    std::vector<Trade> submitLimit(Order order);
    bool cancel(std::uint64_t orderId);
    std::optional<ExecutionReport> replace(std::uint64_t id, std::int64_t price,
                                         std::uint32_t quantity, std::uint64_t timestamp);
    std::optional<Order> find(std::uint64_t id) const;
    std::vector<Order> snapshot() const;
    void restore(const std::vector<Order>& orders, std::uint64_t tradedQuantity);
    std::optional<std::string> invariantViolation() const;
    std::uint64_t stateHash() const;

    TopOfBook top() const;
    std::vector<Level> bidLevels(std::size_t depth) const;
    std::vector<Level> askLevels(std::size_t depth) const;

    std::uint64_t totalTradedQuantity() const;
    std::size_t liveOrderCount() const;

private:
    using BidBook = std::map<std::int64_t, std::deque<Order>, std::greater<std::int64_t>>;
    using AskBook = std::map<std::int64_t, std::deque<Order>>;

    struct Locator {
        Side side{};
        std::int64_t priceTicks{};
    };

    static Level makeLevel(std::int64_t priceTicks, const std::deque<Order>& orders);
    static void validate(const Order& order, OrderType type, TimeInForce tif);

    std::vector<Trade> matchBuy(Order& incoming, OrderType type);
    std::vector<Trade> matchSell(Order& incoming, OrderType type);
    void addResting(Order order);
    void eraseEmptyBestLevels();

    BidBook bids_;
    AskBook asks_;
    std::unordered_map<std::uint64_t, Locator> index_;
    std::uint64_t tradedQuantity_{};
};

std::string formatPrice(std::int64_t priceTicks);
std::uint64_t hashState(const std::vector<Order>& orders, std::uint64_t tradedQuantity);

}  // namespace quant
