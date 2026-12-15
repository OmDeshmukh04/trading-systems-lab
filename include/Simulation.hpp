#pragma once
#include "RiskGateway.hpp"
#include <functional>
#include <queue>
#include <filesystem>

namespace quant {
enum class FeedResult { Applied, Duplicate, Gap, Blocked };
class SequenceGate {
public:
    FeedResult accept(std::uint64_t sequence);
    void synchronize(std::uint64_t nextSequence);
    bool healthy() const { return healthy_; }
    std::uint64_t expected() const { return expected_; }
private:
    std::uint64_t expected_{1};
    std::uint64_t highest_{};
    bool healthy_{};
};

class Scheduler {
public:
    void at(std::uint64_t time, std::function<void()> callback);
    void run();
    std::uint64_t now() const { return now_; }
private:
    struct Event { std::uint64_t time, sequence; std::function<void()> callback; };
    struct Later {
        bool operator()(const Event& a, const Event& b) const {
            return a.time > b.time || (a.time == b.time && a.sequence > b.sequence);
        }
    };
    std::priority_queue<Event, std::vector<Event>, Later> events_;
    std::uint64_t now_{};
    std::uint64_t sequence_{};
};

struct AuditRow {
    std::uint64_t timeNs{};
    std::string kind;
    std::uint64_t orderId{};
    std::uint32_t quantity{};
    std::int64_t priceTicks{}, position{}, cashTicks{};
    std::string detail;
    bool operator==(const AuditRow&) const = default;
};
struct DemoResult {
    std::vector<AuditRow> audit;
    std::vector<Order> book;
    std::int64_t position{}, cashTicks{};
    std::uint64_t tradedQuantity{};
    std::size_t remainingReservations{};
    bool operator==(const DemoResult&) const = default;
};
DemoResult runDemo(std::uint64_t seed);
void writeDemo(const DemoResult& result, std::uint64_t seed, const std::filesystem::path& directory);
}
