#pragma once

#include "OrderBook.hpp"
#include <limits>
#include <memory_resource>
#include <stdexcept>

namespace quant {

class PoolExhausted : public std::length_error {
public:
    PoolExhausted() : std::length_error("order slot pool exhausted") {}
};

struct PoolResources {
    std::size_t capacity{}, liveSlots{}, peakLiveSlots{}, slotAcquisitions{}, slotReleases{};
    std::size_t exhaustionRejections{}, slotBufferBytes{};
    // These cover this book's PMR slots, ID index and price levels only.
    std::size_t allocationCalls{}, deallocationCalls{}, allocatedBytes{}, liveBytes{}, peakBytes{};
    // std::vector<Trade> growth is counted separately; snapshots/harness are not tracked.
    std::size_t reportBufferAllocations{}, reportBufferBytes{};
};

class PooledOrderBook {
public:
    explicit PooledOrderBook(std::size_t capacity = 65'536);
    PooledOrderBook(const PooledOrderBook&) = delete;
    PooledOrderBook& operator=(const PooledOrderBook&) = delete;
    PooledOrderBook(PooledOrderBook&&) = delete;
    PooledOrderBook& operator=(PooledOrderBook&&) = delete;

    ExecutionReport submit(Order order, OrderType type = OrderType::Limit,
                           TimeInForce tif = TimeInForce::GTC);
    std::vector<Trade> submitLimit(Order order);
    bool cancel(std::uint64_t id);
    std::optional<ExecutionReport> replace(std::uint64_t id, std::int64_t price,
                                         std::uint32_t quantity, std::uint64_t timestamp);
    std::optional<Order> find(std::uint64_t id) const;
    std::vector<Order> snapshot() const;
    std::optional<std::string> invariantViolation() const;
    std::uint64_t stateHash() const;
    TopOfBook top() const;
    std::vector<Level> bidLevels(std::size_t depth) const;
    std::vector<Level> askLevels(std::size_t depth) const;
    std::uint64_t totalTradedQuantity() const { return traded_; }
    std::size_t liveOrderCount() const { return live_; }
    PoolResources resources() const;

private:
    static constexpr auto none = std::numeric_limits<std::size_t>::max();
    struct Fifo {
        std::size_t head{none}, tail{none}, count{};
        std::uint64_t quantity{};
    };
    struct Slot {
        Order order;
        std::size_t previous{none}, next{none};
        Fifo* level{};
        bool active{};
    };
    class Resource final : public std::pmr::memory_resource {
    public:
        std::size_t allocations{}, deallocations{}, bytes{}, liveBytes{}, peakBytes{};
    private:
        void* do_allocate(std::size_t bytes, std::size_t alignment) override;
        void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) override;
        bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override;
    };

    static void validate(const Order& order, OrderType type, TimeInForce tif);
    ExecutionReport execute(Order order, OrderType type, TimeInForce tif, std::size_t replaced);
    void removeSlot(std::size_t slot, Fifo* preserve = nullptr, bool eraseIndex = true);
    void append(Order order, Fifo& level);

    Resource memory_;
    std::pmr::vector<Slot> slots_;
    std::pmr::unordered_map<std::uint64_t, std::size_t> index_;
    std::pmr::map<std::int64_t, Fifo, std::greater<std::int64_t>> bids_;
    std::pmr::map<std::int64_t, Fifo> asks_;
    std::size_t free_{none}, live_{}, peakLive_{}, acquired_{}, released_{}, exhausted_{};
    std::size_t reportAllocations_{}, reportBytes_{};
    std::uint64_t traded_{};
};

}  // namespace quant
