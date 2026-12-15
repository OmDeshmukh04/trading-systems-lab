#include "Simulation.hpp"
#include <algorithm>
#include <fstream>
#include <limits>
#include <numeric>
#include <random>
#include <stdexcept>

namespace quant {
FeedResult SequenceGate::accept(std::uint64_t sequence) {
    if (!sequence || sequence == std::numeric_limits<std::uint64_t>::max()) throw std::invalid_argument("invalid sequence");
    highest_ = std::max(highest_, sequence);
    if (!healthy_) return FeedResult::Blocked;
    if (sequence < expected_) return FeedResult::Duplicate;
    if (sequence > expected_) { healthy_ = false; return FeedResult::Gap; }
    ++expected_;
    return FeedResult::Applied;
}
void SequenceGate::synchronize(std::uint64_t nextSequence) {
    if (!nextSequence || nextSequence == std::numeric_limits<std::uint64_t>::max() ||
        nextSequence <= highest_ || nextSequence < expected_)
        throw std::invalid_argument("snapshot is older than observed feed state");
    expected_ = nextSequence;
    healthy_ = true;
}

void Scheduler::at(std::uint64_t time, std::function<void()> callback) {
    if (time < now_ || !callback) throw std::invalid_argument("invalid scheduled event");
    events_.push({time, sequence_++, std::move(callback)});
}
void Scheduler::run() {
    while (!events_.empty()) {
        auto event = events_.top();
        events_.pop();
        now_ = event.time;
        event.callback();
    }
}

DemoResult runDemo(std::uint64_t seed) {
    OrderBook venue;
    RiskGateway risk;
    SequenceGate feed;
    Scheduler clock;
    std::mt19937_64 rng(seed);
    const auto latency = 500 + rng() % 201;
    const auto firstQuantity = static_cast<std::uint32_t>(4 + rng() % 4);
    std::uint64_t nextOrder = 100, nextExternal = 10'000, execution = 0;
    std::optional<Fill> firstFill;
    DemoResult result;
    const auto record = [&](const std::string& kind, std::uint64_t id = 0, std::uint32_t qty = 0,
                            std::int64_t price = 0, const std::string& detail = "") {
        result.audit.push_back({clock.now(), kind, id, qty, price, risk.position(), risk.cashTicks(), detail});
    };
    const auto account = [&](const ExecutionReport& report) {
        for (const auto& trade : report.trades) {
            record("venue_trade", trade.aggressorId, trade.quantity, trade.priceTicks, "resting=" + std::to_string(trade.restingId));
            for (const auto id : {trade.aggressorId, trade.restingId}) {
                if (risk.hasOrder(id)) {
                    Fill fill{++execution, id, trade.priceTicks, trade.quantity};
                    risk.applyFill(fill);
                    if (!firstFill) firstFill = fill;
                    record("strategy_fill", id, trade.quantity, trade.priceTicks, "execution=" + std::to_string(fill.executionId));
                }
            }
        }
        if (const auto error = venue.invariantViolation()) throw std::logic_error(*error);
    };
    const auto quote = [&] {
        const auto market = venue.top();
        if (!market.bestBid || !market.bestAsk) return;
        const auto fair = std::midpoint(market.bestBid->priceTicks, market.bestAsk->priceTicks)
                          - std::clamp(risk.position() / 4, std::int64_t{-3}, std::int64_t{3});
        for (const auto side : {Side::Buy, Side::Sell}) {
            Order order{nextOrder++, side, fair + (side == Side::Buy ? -5 : 5), 10, clock.now()};
            const auto decision = risk.reserve(order);
            record("risk_decision", order.id, order.quantity, order.priceTicks, toString(decision));
            if (decision == RiskDecision::Approved) {
                clock.at(clock.now() + latency, [&, order] {
                    account(venue.submit(order));
                    record("order_ack", order.id, order.quantity, order.priceTicks);
                });
            }
        }
    };
    const auto cancelAll = [&] {
        for (const auto& order : risk.outstanding()) {
            risk.requestCancel(order.id);
            record("cancel_requested", order.id, order.quantity, order.priceTicks);
            clock.at(clock.now() + latency, [&, id = order.id] {
                venue.cancel(id);
                risk.acknowledgeCancel(id);
                record("cancel_ack", id);
            });
        }
    };
    const auto aggressive = [&](Side side, std::uint32_t quantity) {
        account(venue.submit({nextExternal++, side, 0, quantity, clock.now()}, OrderType::Market));
    };
    clock.at(0, [&] {
        venue.submitLimit({1, Side::Buy, 9990, 500, 0});
        venue.submitLimit({2, Side::Sell, 10010, 500, 0});
        feed.synchronize(1);
        feed.accept(1);
        risk.setMarketHealthy(true);
        record("feed_live", 0, 0, 0, "synthetic_seed=" + std::to_string(seed));
        quote();
    });
    clock.at(10'000, [&] { aggressive(Side::Buy, firstQuantity); });
    clock.at(12'000, [&] {
        if (!firstFill || risk.applyFill(*firstFill)) throw std::logic_error("duplicate fill was applied");
        record("duplicate_fill_ignored", firstFill->orderId);
    });
    clock.at(20'000, [&] {
        if (feed.accept(3) != FeedResult::Gap) throw std::logic_error("expected feed gap");
        risk.setMarketHealthy(false);
        record("feed_gap", 0, 0, 0, "expected=2;received=3");
        cancelAll();
        const auto blocked = risk.reserve({900, Side::Buy, 9990, 1, clock.now()});
        record("risk_decision", 900, 1, 9990, toString(blocked));
        if (blocked != RiskDecision::StaleMarket) throw std::logic_error("stale quote was approved");
        clock.at(clock.now() + latency / 2, [&] { aggressive(Side::Buy, 2); });
    });
    clock.at(40'000, [&] {
        if (venue.invariantViolation() || !risk.outstanding().empty()) throw std::logic_error("recovery state is inconsistent");
        feed.synchronize(4);
        risk.setMarketHealthy(true);
        record("feed_recovered", 0, 0, 0, "trusted_local_snapshot;next_sequence=4");
        quote();
    });
    clock.at(50'000, [&] {
        if (feed.accept(4) != FeedResult::Applied || feed.accept(4) != FeedResult::Duplicate)
            throw std::logic_error("sequence gate failed");
        record("duplicate_feed_ignored");
    });
    clock.at(60'000, [&] { aggressive(Side::Sell, 12); });
    clock.at(80'000, [&] {
        risk.setKillSwitch(true);
        record("kill_switch");
        cancelAll();
    });
    clock.run();
    result.book = venue.snapshot();
    result.tradedQuantity = venue.totalTradedQuantity();
    result.position = risk.position();
    result.cashTicks = risk.cashTicks();
    result.remainingReservations = risk.outstanding().size();
    return result;
}

void writeDemo(const DemoResult& result, std::uint64_t seed, const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.open(directory / "audit.csv");
    out << "schema_version,event_index,virtual_time_ns,kind,order_id,quantity,price_ticks,position,cash_ticks,detail\n";
    for (std::size_t i = 0; i < result.audit.size(); ++i) {
        const auto& r = result.audit[i];
        out << "1," << i << ',' << r.timeNs << ',' << r.kind << ',' << r.orderId << ',' << r.quantity << ','
            << r.priceTicks << ',' << r.position << ',' << r.cashTicks << ',' << r.detail << '\n';
    }
    out.close();
    out.open(directory / "manifest.txt");
    out << "mode=synthetic_local_demo\nseed=" << seed << "\nclock=virtual_nanoseconds\n"
        << "tick_value=0.01\nlot_size=1\ncurrency=unspecified_simulation_units\nfees=0\n"
        << "recovery=trusted_in_process_venue_snapshot\nposition=" << result.position
        << "\ncash_ticks=" << result.cashTicks << "\nreservations=" << result.remainingReservations
        << "\nbook_hash=" << hashState(result.book, result.tradedQuantity)
        << "\nlimitations=no_network_no_disk_recovery_no_ITCH_no_separate_ack_latency\n";
    out.close();
}
}
