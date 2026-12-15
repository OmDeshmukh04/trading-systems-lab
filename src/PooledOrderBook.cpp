#include "PooledOrderBook.hpp"

#include <algorithm>
#include <cassert>

namespace quant {

void* PooledOrderBook::Resource::do_allocate(std::size_t size, std::size_t alignment) {
    auto* pointer = std::pmr::new_delete_resource()->allocate(size, alignment);
    ++allocations;
    bytes += size;
    liveBytes += size;
    peakBytes = std::max(peakBytes, liveBytes);
    return pointer;
}

void PooledOrderBook::Resource::do_deallocate(void* pointer, std::size_t size, std::size_t alignment) {
    std::pmr::new_delete_resource()->deallocate(pointer, size, alignment);
    ++deallocations;
    liveBytes -= size;
}

bool PooledOrderBook::Resource::do_is_equal(const std::pmr::memory_resource& other) const noexcept {
    return this == &other;
}

PooledOrderBook::PooledOrderBook(std::size_t capacity)
    : slots_(&memory_), index_(&memory_), bids_(&memory_), asks_(&memory_) {
    if (!capacity) throw std::invalid_argument("pool capacity must be positive");
    slots_.resize(capacity);
    index_.reserve(capacity);
    for (std::size_t i = 0; i + 1 < capacity; ++i) slots_[i].next = i + 1;
    free_ = 0;
}

void PooledOrderBook::validate(const Order& order, OrderType type, TimeInForce tif) {
    if (!order.id || !order.quantity) throw std::invalid_argument("id and quantity must be positive");
    if (order.side != Side::Buy && order.side != Side::Sell) throw std::invalid_argument("invalid side");
    if (type != OrderType::Limit && type != OrderType::Market) throw std::invalid_argument("invalid order type");
    if (tif != TimeInForce::GTC && tif != TimeInForce::IOC) throw std::invalid_argument("invalid time in force");
    if ((type == OrderType::Limit && order.priceTicks <= 0) || (type == OrderType::Market && order.priceTicks != 0))
        throw std::invalid_argument("limit price must be positive; market price must be zero");
}

ExecutionReport PooledOrderBook::submit(Order order, OrderType type, TimeInForce tif) {
    validate(order, type, tif);
    if (index_.contains(order.id)) throw std::invalid_argument("duplicate order id");
    return execute(order, type, tif, none);
}

std::vector<Trade> PooledOrderBook::submitLimit(Order order) { return submit(order).trades; }

std::optional<ExecutionReport> PooledOrderBook::replace(std::uint64_t id, std::int64_t price,
                                                       std::uint32_t quantity, std::uint64_t timestamp) {
    const auto found = index_.find(id);
    if (found == index_.end()) return std::nullopt;
    Order order{id, slots_[found->second].order.side, price, quantity, timestamp};
    validate(order, OrderType::Limit, TimeInForce::GTC);
    return execute(order, OrderType::Limit, TimeInForce::GTC, found->second);
}

ExecutionReport PooledOrderBook::execute(Order order, OrderType type, TimeInForce tif, std::size_t replaced) {
    ExecutionReport report;
    std::size_t freedByMatches = 0;
    // Materialize the complete report before changing the book. Capacity and allocation
    // failures therefore cannot leave partially executed orders or lose a replacement.
    const auto plan = [&](const auto& levels) {
        for (const auto& [price, level] : levels) {
            if (!order.quantity || (type == OrderType::Limit &&
                (order.side == Side::Buy ? price > order.priceTicks : price < order.priceTicks))) break;
            for (auto slot = level.head; slot != none && order.quantity; slot = slots_[slot].next) {
                const auto& resting = slots_[slot].order;
                const auto quantity = std::min(resting.quantity, order.quantity);
                const auto oldCapacity = report.trades.capacity();
                report.trades.push_back({order.id, resting.id, price, quantity});
                if (report.trades.capacity() != oldCapacity) {
                    ++reportAllocations_;
                    reportBytes_ += report.trades.capacity() * sizeof(Trade);
                }
                order.quantity -= quantity;
                report.filledQuantity += quantity;
                freedByMatches += quantity == resting.quantity;
            }
        }
    };
    if (order.side == Side::Buy) plan(asks_); else plan(bids_);
    const bool rests = order.quantity && type == OrderType::Limit && tif == TimeInForce::GTC;
    if (rests && free_ == none && !freedByMatches && replaced == none) {
        ++exhausted_;
        throw PoolExhausted();
    }

    Fifo* target = nullptr;
    bool insertedIndex = false;
    if (rests) {
        if (replaced == none) {
            index_.emplace(order.id, none);
            insertedIndex = true;
        }
        try {
            if (order.side == Side::Buy) target = &bids_.try_emplace(order.priceTicks).first->second;
            else target = &asks_.try_emplace(order.priceTicks).first->second;
        } catch (...) {
            if (insertedIndex) index_.erase(order.id);
            throw;
        }
    }

    // Everything below uses existing storage and non-throwing order/trade operations.
    if (replaced != none) removeSlot(replaced, target, !rests);
    for (const auto& trade : report.trades) {
        const auto slot = index_.find(trade.restingId)->second;
        auto& resting = slots_[slot];
        resting.order.quantity -= trade.quantity;
        resting.level->quantity -= trade.quantity;
        traded_ += trade.quantity;
        if (!resting.order.quantity) removeSlot(slot);
    }
    if (rests) {
        append(order, *target);
        report.restingQuantity = order.quantity;
    } else report.canceledQuantity = order.quantity;
    return report;
}

void PooledOrderBook::append(Order order, Fifo& level) {
    assert(free_ != none);
    const auto id = free_;
    auto& slot = slots_[id];
    free_ = slot.next;
    slot = {order, level.tail, none, &level, true};
    if (level.tail != none) slots_[level.tail].next = id;
    else level.head = id;
    level.tail = id;
    ++level.count;
    level.quantity += order.quantity;
    index_.find(order.id)->second = id;
    ++live_;
    ++acquired_;
    peakLive_ = std::max(peakLive_, live_);
}

void PooledOrderBook::removeSlot(std::size_t id, Fifo* preserve, bool eraseIndex) {
    auto& slot = slots_[id];
    auto& level = *slot.level;
    if (slot.previous == none) level.head = slot.next;
    else slots_[slot.previous].next = slot.next;
    if (slot.next == none) level.tail = slot.previous;
    else slots_[slot.next].previous = slot.previous;
    --level.count;
    level.quantity -= slot.order.quantity;
    if (eraseIndex) index_.erase(slot.order.id);
    if (!level.count && &level != preserve) {
        if (slot.order.side == Side::Buy) bids_.erase(slot.order.priceTicks);
        else asks_.erase(slot.order.priceTicks);
    }
    slot.active = false;
    slot.level = nullptr;
    slot.previous = none;
    slot.next = free_;
    free_ = id;
    --live_;
    ++released_;
}

bool PooledOrderBook::cancel(std::uint64_t id) {
    const auto found = index_.find(id);
    if (found == index_.end()) return false;
    removeSlot(found->second);
    return true;
}

std::optional<Order> PooledOrderBook::find(std::uint64_t id) const {
    const auto found = index_.find(id);
    if (found == index_.end()) return std::nullopt;
    return slots_[found->second].order;
}

std::vector<Order> PooledOrderBook::snapshot() const {
    std::vector<Order> orders;
    orders.reserve(live_);
    const auto appendLevels = [&](const auto& levels) {
        for (const auto& [price, level] : levels) {
            (void)price;
            for (auto slot = level.head; slot != none; slot = slots_[slot].next) orders.push_back(slots_[slot].order);
        }
    };
    appendLevels(bids_);
    appendLevels(asks_);
    return orders;
}

TopOfBook PooledOrderBook::top() const {
    TopOfBook result;
    if (!bids_.empty()) {
        const auto& [price, level] = *bids_.begin();
        result.bestBid = Level{price, level.quantity, level.count};
    }
    if (!asks_.empty()) {
        const auto& [price, level] = *asks_.begin();
        result.bestAsk = Level{price, level.quantity, level.count};
    }
    return result;
}

std::vector<Level> PooledOrderBook::bidLevels(std::size_t depth) const {
    std::vector<Level> result;
    for (const auto& [price, level] : bids_) {
        if (result.size() == depth) break;
        result.push_back({price, level.quantity, level.count});
    }
    return result;
}

std::vector<Level> PooledOrderBook::askLevels(std::size_t depth) const {
    std::vector<Level> result;
    for (const auto& [price, level] : asks_) {
        if (result.size() == depth) break;
        result.push_back({price, level.quantity, level.count});
    }
    return result;
}

std::uint64_t PooledOrderBook::stateHash() const { return hashState(snapshot(), traded_); }

PoolResources PooledOrderBook::resources() const {
    return {slots_.size(), live_, peakLive_, acquired_, released_, exhausted_, slots_.capacity() * sizeof(Slot),
            memory_.allocations, memory_.deallocations, memory_.bytes, memory_.liveBytes, memory_.peakBytes,
            reportAllocations_, reportBytes_};
}

std::optional<std::string> PooledOrderBook::invariantViolation() const {
    std::vector<bool> seen(slots_.size());
    std::size_t total = 0;
    const auto inspect = [&](const auto& levels, Side side) -> std::optional<std::string> {
        for (const auto& [price, level] : levels) {
            if (!level.count || level.head == none || level.tail == none) return "empty price level";
            std::size_t count = 0, previous = none;
            std::uint64_t quantity = 0;
            for (auto id = level.head; id != none; id = slots_[id].next) {
                if (id >= slots_.size() || seen[id]) return "invalid or cyclic slot chain";
                seen[id] = true;
                const auto& slot = slots_[id];
                if (!slot.active || slot.level != &level || slot.previous != previous) return "broken slot links";
                const auto& order = slot.order;
                if (!order.id || !order.quantity || order.priceTicks != price || price <= 0 || order.side != side)
                    return "invalid resting order";
                const auto found = index_.find(order.id);
                if (found == index_.end() || found->second != id) return "index mismatch";
                previous = id;
                quantity += order.quantity;
                ++count;
            }
            if (previous != level.tail || count != level.count || quantity != level.quantity) return "level totals mismatch";
            total += count;
        }
        return std::nullopt;
    };
    if (auto error = inspect(bids_, Side::Buy)) return error;
    if (auto error = inspect(asks_, Side::Sell)) return error;
    if (total != live_ || total != index_.size()) return "live count mismatch";
    for (auto id = free_; id != none; id = slots_[id].next) {
        if (id >= slots_.size() || seen[id] || slots_[id].active) return "invalid free list";
        seen[id] = true;
        ++total;
    }
    if (total != slots_.size()) return "unreachable pool slot";
    if (!bids_.empty() && !asks_.empty() && bids_.begin()->first >= asks_.begin()->first) return "crossed book";
    return std::nullopt;
}

}  // namespace quant
