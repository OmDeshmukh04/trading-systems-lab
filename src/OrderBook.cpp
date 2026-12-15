#include "OrderBook.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

namespace quant {

std::string formatPrice(std::int64_t priceTicks) {
    const auto magnitude = priceTicks < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(priceTicks)
                                          : static_cast<std::uint64_t>(priceTicks);
    std::ostringstream out;
    if (priceTicks < 0) out << '-';
    out << (magnitude / 100) << "." << std::setfill('0') << std::setw(2) << magnitude % 100;
    return out.str();
}

std::vector<Trade> OrderBook::submitLimit(Order order) {
    return submit(order).trades;
}

ExecutionReport OrderBook::submit(Order order, OrderType type, TimeInForce tif) {
    validate(order, type, tif);
    if (index_.count(order.id) != 0) {
        throw std::invalid_argument("duplicate order id");
    }

    const auto initialQuantity = order.quantity;
    auto trades = (order.side == Side::Buy) ? matchBuy(order, type) : matchSell(order, type);
    ExecutionReport report{std::move(trades), initialQuantity - order.quantity, 0, 0};

    if (order.quantity > 0) {
        if (type == OrderType::Limit && tif == TimeInForce::GTC) {
            addResting(order);
            report.restingQuantity = order.quantity;
        } else report.canceledQuantity = order.quantity;
    }
    eraseEmptyBestLevels();
    return report;
}

std::optional<ExecutionReport> OrderBook::replace(std::uint64_t id, std::int64_t price,
                                                std::uint32_t quantity, std::uint64_t timestamp) {
    const auto old = find(id);
    if (!old) return std::nullopt;
    Order next{id, old->side, price, quantity, timestamp};
    validate(next, OrderType::Limit, TimeInForce::GTC);
    cancel(id);
    return submit(next);
}

std::optional<Order> OrderBook::find(std::uint64_t id) const {
    const auto where = index_.find(id);
    if (where == index_.end()) return std::nullopt;
    const auto& orders = where->second.side == Side::Buy
        ? bids_.at(where->second.priceTicks) : asks_.at(where->second.priceTicks);
    const auto order = std::find_if(orders.begin(), orders.end(), [id](const auto& o) { return o.id == id; });
    if (order == orders.end()) throw std::logic_error("order index is inconsistent");
    return *order;
}

bool OrderBook::cancel(std::uint64_t orderId) {
    auto location = index_.find(orderId);
    if (location == index_.end()) {
        return false;
    }

    auto removeFromLevel = [orderId](auto& orders) {
        auto found = std::find_if(orders.begin(), orders.end(), [orderId](const Order& order) {
            return order.id == orderId;
        });
        if (found == orders.end()) {
            return false;
        }
        orders.erase(found);
        return true;
    };

    const auto side = location->second.side;
    const auto price = location->second.priceTicks;
    bool removed = false;

    if (side == Side::Buy) {
        auto level = bids_.find(price);
        removed = level != bids_.end() && removeFromLevel(level->second);
        if (level != bids_.end() && level->second.empty()) {
            bids_.erase(level);
        }
    } else {
        auto level = asks_.find(price);
        removed = level != asks_.end() && removeFromLevel(level->second);
        if (level != asks_.end() && level->second.empty()) {
            asks_.erase(level);
        }
    }

    index_.erase(location);
    return removed;
}

TopOfBook OrderBook::top() const {
    TopOfBook result;
    if (!bids_.empty()) {
        result.bestBid = makeLevel(bids_.begin()->first, bids_.begin()->second);
    }
    if (!asks_.empty()) {
        result.bestAsk = makeLevel(asks_.begin()->first, asks_.begin()->second);
    }
    return result;
}

std::vector<Level> OrderBook::bidLevels(std::size_t depth) const {
    std::vector<Level> levels;
    for (const auto& [price, orders] : bids_) {
        if (levels.size() == depth) {
            break;
        }
        levels.push_back(makeLevel(price, orders));
    }
    return levels;
}

std::vector<Level> OrderBook::askLevels(std::size_t depth) const {
    std::vector<Level> levels;
    for (const auto& [price, orders] : asks_) {
        if (levels.size() == depth) {
            break;
        }
        levels.push_back(makeLevel(price, orders));
    }
    return levels;
}

std::uint64_t OrderBook::totalTradedQuantity() const {
    return tradedQuantity_;
}

std::size_t OrderBook::liveOrderCount() const {
    return index_.size();
}

Level OrderBook::makeLevel(std::int64_t priceTicks, const std::deque<Order>& orders) {
    std::uint64_t quantity = 0;
    for (const auto& order : orders) {
        quantity += order.quantity;
    }
    return Level{priceTicks, quantity, orders.size()};
}

void OrderBook::validate(const Order& order, OrderType type, TimeInForce tif) {
    if (order.id == 0 || order.quantity == 0) throw std::invalid_argument("id and quantity must be positive");
    if (order.side != Side::Buy && order.side != Side::Sell) throw std::invalid_argument("invalid side");
    if (type != OrderType::Limit && type != OrderType::Market) throw std::invalid_argument("invalid order type");
    if (tif != TimeInForce::GTC && tif != TimeInForce::IOC) throw std::invalid_argument("invalid time in force");
    if ((type == OrderType::Limit && order.priceTicks <= 0) || (type == OrderType::Market && order.priceTicks != 0))
        throw std::invalid_argument("limit price must be positive; market price must be zero");
}

std::vector<Trade> OrderBook::matchBuy(Order& incoming, OrderType type) {
    std::vector<Trade> trades;

    while (incoming.quantity > 0 && !asks_.empty()) {
        auto bestAsk = asks_.begin();
        if (type == OrderType::Limit && bestAsk->first > incoming.priceTicks) {
            break;
        }

        auto& restingQueue = bestAsk->second;
        auto& resting = restingQueue.front();
        const auto traded = std::min(incoming.quantity, resting.quantity);

        trades.push_back(Trade{incoming.id, resting.id, resting.priceTicks, traded});
        incoming.quantity -= traded;
        resting.quantity -= traded;
        tradedQuantity_ += traded;

        if (resting.quantity == 0) {
            index_.erase(resting.id);
            restingQueue.pop_front();
        }
        if (restingQueue.empty()) {
            asks_.erase(bestAsk);
        }
    }

    return trades;
}

std::vector<Trade> OrderBook::matchSell(Order& incoming, OrderType type) {
    std::vector<Trade> trades;

    while (incoming.quantity > 0 && !bids_.empty()) {
        auto bestBid = bids_.begin();
        if (type == OrderType::Limit && bestBid->first < incoming.priceTicks) {
            break;
        }

        auto& restingQueue = bestBid->second;
        auto& resting = restingQueue.front();
        const auto traded = std::min(incoming.quantity, resting.quantity);

        trades.push_back(Trade{incoming.id, resting.id, resting.priceTicks, traded});
        incoming.quantity -= traded;
        resting.quantity -= traded;
        tradedQuantity_ += traded;

        if (resting.quantity == 0) {
            index_.erase(resting.id);
            restingQueue.pop_front();
        }
        if (restingQueue.empty()) {
            bids_.erase(bestBid);
        }
    }

    return trades;
}

void OrderBook::addResting(Order order) {
    auto& book = order.side == Side::Buy ? bids_[order.priceTicks] : asks_[order.priceTicks];
    index_[order.id] = Locator{order.side, order.priceTicks};
    book.push_back(order);
}

void OrderBook::eraseEmptyBestLevels() {
    while (!bids_.empty() && bids_.begin()->second.empty()) {
        bids_.erase(bids_.begin());
    }
    while (!asks_.empty() && asks_.begin()->second.empty()) {
        asks_.erase(asks_.begin());
    }
}

std::vector<Order> OrderBook::snapshot() const {
    std::vector<Order> orders;
    orders.reserve(index_.size());
    for (const auto& [price, level] : bids_) orders.insert(orders.end(), level.begin(), level.end());
    for (const auto& [price, level] : asks_) orders.insert(orders.end(), level.begin(), level.end());
    return orders;
}

void OrderBook::restore(const std::vector<Order>& orders, std::uint64_t tradedQuantity) {
    OrderBook candidate;
    for (const auto& order : orders) {
        if (!candidate.submit(order).trades.empty()) throw std::invalid_argument("crossed snapshot");
    }
    if (candidate.snapshot() != orders) throw std::invalid_argument("snapshot is not in canonical order");
    candidate.tradedQuantity_ = tradedQuantity;
    *this = std::move(candidate);
}

std::optional<std::string> OrderBook::invariantViolation() const {
    std::unordered_set<std::uint64_t> ids;
    const auto inspect = [&](const auto& levels, Side side) -> std::optional<std::string> {
        for (const auto& [price, orders] : levels) {
            if (orders.empty()) return "empty price level";
            for (const auto& order : orders) {
                if (!order.id || !order.quantity || order.priceTicks <= 0) return "invalid resting order";
                if (order.side != side || order.priceTicks != price) return "wrong level";
                if (!ids.insert(order.id).second) return "duplicate live id";
                const auto entry = index_.find(order.id);
                if (entry == index_.end() || entry->second.side != side || entry->second.priceTicks != price)
                    return "index mismatch";
            }
        }
        return std::nullopt;
    };
    if (auto error = inspect(bids_, Side::Buy)) return error;
    if (auto error = inspect(asks_, Side::Sell)) return error;
    if (ids.size() != index_.size()) return "index size mismatch";
    if (!bids_.empty() && !asks_.empty() && bids_.begin()->first >= asks_.begin()->first) return "crossed book";
    return std::nullopt;
}

std::uint64_t hashState(const std::vector<Order>& orders, std::uint64_t tradedQuantity) {
    std::uint64_t hash = 14695981039346656037ULL;
    const auto append = [&](std::uint64_t value) {
        for (unsigned shift = 0; shift < 64; shift += 8) {
            hash ^= (value >> shift) & 0xffU;
            hash *= 1099511628211ULL;
        }
    };
    append(orders.size());
    for (const auto& order : orders) {
        append(order.id); append(order.side == Side::Buy ? 0 : 1);
        append(static_cast<std::uint64_t>(order.priceTicks)); append(order.quantity); append(order.timestamp);
    }
    append(tradedQuantity);
    return hash;
}

std::uint64_t OrderBook::stateHash() const { return hashState(snapshot(), tradedQuantity_); }

}  // namespace quant
