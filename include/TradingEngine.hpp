#pragma once
#include "RiskGateway.hpp"
#include <filesystem>
#include <map>

namespace quant {
struct TradingConfig {
    std::uint64_t seed{42};
    std::uint32_t rounds{24};
    std::uint64_t orderLatency{500}, feedLatency{800}, reportLatency{700};
    std::string fault{"all"};
    std::int64_t maxPosition{20};
    std::uint32_t quoteQuantity{5};
    std::string strategy{"inventory_skew"};
    std::uint32_t halfSpread{3};
    std::int64_t drawdownLimit{};
    static TradingConfig fromJson(const Json& value);
    Json json() const;
};

class TradingEngine {
public:
    explicit TradingEngine(TradingConfig config = {});
    bool pending() const { return !events_.empty(); }
    Json nextEvent() const;
    void step(const Json* expected = nullptr);
    void run();
    Json snapshot() const;
    static TradingEngine restore(const Json& state);
    Json report(const std::string& runId) const;
    const Json& audit() const { return audit_; }
private:
    struct ManagedOrder {
        Order original;
        std::uint32_t filled{}, leaves{};
        std::string state{"PendingNew"};
        bool cancelPending{}, acknowledged{};
        std::uint64_t cause{};
    };
    struct Event { std::uint64_t time{}, serial{}, cause{}; std::string kind; Json data; };
    TradingEngine(TradingConfig config, bool initialize);
    void schedule(std::uint64_t time, std::string kind, Json data = Json::object());
    void dispatch(const Event& event);
    void emitMarket(bool allowDrop = false);
    void accountVenue(const ExecutionReport& report);
    bool applyExecution(const Fill& fill);
    void quote();
    void cancelAll();
    void requestRecovery();
    void applyMarket(const Json& data, bool recovery);
    void record(const Event& event);
    void assertState() const;
    void checkDrawdown();
    Json ordersJson() const;
    static Json eventJson(const Event& event);
    static Json depth(const std::vector<Order>& orders);
    std::int64_t mid() const;
    bool enabled(const std::string& fault) const;

    TradingConfig config_;
    OrderBook venue_;
    RiskGateway risk_;
    std::map<std::uint64_t,ManagedOrder> orders_;
    std::map<std::uint64_t,Fill> executions_;
    std::vector<Order> market_;
    std::map<std::pair<std::uint64_t,std::uint64_t>,Event> events_;
    Json audit_ = Json::array();
    std::uint64_t now_{}, serial_{}, cause_{}, nextOrder_{1000}, nextExternal_{1000000}, nextExecution_{};
    std::uint64_t feedSequence_{}, expectedFeed_{1}, highestFeed_{}, marketReceiveTime_{}, roundDuration_{};
    std::uint64_t duplicates_{}, blocked_{}, rejected_{}, recoveryCount_{};
    std::string health_{"synchronizing"}, detail_;
    bool connected_{true}, killed_{}, dropNext_{}, dropped_{}, duplicatedFill_{}, recoveryPending_{};
    std::int64_t peakEquity_{};
    bool drawdownTriggered_{};
};

Json simulateTrading(const TradingConfig& config, const std::filesystem::path& directory,
                     std::size_t checkpointAfter = 40, std::size_t stopAfter = 0);
Json recoverTrading(const std::filesystem::path& directory, bool allowTruncatedTail = false);
}
