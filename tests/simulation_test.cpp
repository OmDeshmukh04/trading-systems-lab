#include "Simulation.hpp"
#include "Statistics.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <limits>
#include <random>

using namespace quant;

TEST(Risk, BlocksStaleMarketAndKillSwitch) {
    RiskGateway risk;
    EXPECT_EQ(risk.reserve({1,Side::Buy,100,5,0}), RiskDecision::StaleMarket);
    risk.setMarketHealthy(true);
    risk.setKillSwitch(true);
    EXPECT_EQ(risk.reserve({1,Side::Buy,100,5,0}), RiskDecision::KillSwitch);
    EXPECT_TRUE(risk.outstanding().empty());
}

TEST(Risk, ChecksInvalidSizeNotionalAndDuplicate) {
    RiskGateway risk({10, 20, 1000});
    risk.setMarketHealthy(true);
    EXPECT_EQ(risk.reserve({0,Side::Buy,100,1,0}), RiskDecision::InvalidOrder);
    EXPECT_EQ(risk.reserve({1,Side::Buy,100,11,0}), RiskDecision::OrderSize);
    EXPECT_EQ(risk.reserve({1,Side::Buy,101,10,0}), RiskDecision::Notional);
    EXPECT_EQ(risk.reserve({1,Side::Buy,std::numeric_limits<std::int64_t>::max(),10,0}), RiskDecision::Notional);
    EXPECT_EQ(risk.reserve({1,Side::Buy,100,10,0}), RiskDecision::Approved);
    EXPECT_EQ(risk.reserve({1,Side::Sell,100,10,0}), RiskDecision::DuplicateId);
}

TEST(Risk, OutstandingOrdersCountTowardsWorstCaseExposure) {
    RiskGateway risk;
    risk.setMarketHealthy(true);
    EXPECT_EQ(risk.reserve({1,Side::Buy,100,10,0}), RiskDecision::Approved);
    EXPECT_EQ(risk.reserve({2,Side::Buy,100,10,0}), RiskDecision::Approved);
    EXPECT_EQ(risk.reserve({3,Side::Sell,100,10,0}), RiskDecision::Approved);
    EXPECT_EQ(risk.reserve({4,Side::Buy,100,1,0}), RiskDecision::Position);
    EXPECT_TRUE(risk.applyFill({1,1,100,10}));
    EXPECT_EQ(risk.position(), 10);
    EXPECT_EQ(risk.reservedBuys(), 10);
    EXPECT_EQ(risk.reserve({5,Side::Buy,100,1,0}), RiskDecision::Position);
}

TEST(Risk, PendingCancelRetainsExposureAndCanStillFill) {
    RiskGateway risk({10,10,100000});
    risk.setMarketHealthy(true);
    ASSERT_EQ(risk.reserve({1,Side::Buy,100,10,0}), RiskDecision::Approved);
    EXPECT_TRUE(risk.requestCancel(1));
    EXPECT_EQ(risk.reserve({2,Side::Buy,100,1,0}), RiskDecision::Position);
    EXPECT_TRUE(risk.applyFill({1,1,99,4}));
    EXPECT_EQ(risk.position(), 4);
    EXPECT_EQ(risk.cashTicks(), -396);
    EXPECT_EQ(risk.reservedBuys(), 6);
    EXPECT_TRUE(risk.acknowledgeCancel(1));
    EXPECT_EQ(risk.reservedBuys(), 0);
    EXPECT_EQ(risk.reserve({2,Side::Buy,100,6,0}), RiskDecision::Approved);
}

TEST(Risk, ShortExposureCannotBeNettedAgainstUnfilledBuys) {
    RiskGateway risk({10,10,100000});
    risk.setMarketHealthy(true);
    ASSERT_EQ(risk.reserve({1,Side::Sell,100,10,0}), RiskDecision::Approved);
    ASSERT_EQ(risk.reserve({2,Side::Buy,100,10,0}), RiskDecision::Approved);
    EXPECT_EQ(risk.reserve({3,Side::Sell,100,1,0}), RiskDecision::Position);
    ASSERT_TRUE(risk.applyFill({1,1,100,10}));
    EXPECT_EQ(risk.position(), -10);
    EXPECT_EQ(risk.reservedSells(), 0);
    EXPECT_EQ(risk.reserve({3,Side::Sell,100,1,0}), RiskDecision::Position);
    ASSERT_TRUE(risk.applyFill({2,2,100,10}));
    EXPECT_EQ(risk.position(), 0);
    EXPECT_EQ(risk.cashTicks(), 0);
    EXPECT_EQ(risk.reserve({3,Side::Sell,100,10,0}), RiskDecision::Approved);
}

TEST(Risk, DuplicateFillHasNoEffectAndConflictingDuplicateIsRejected) {
    RiskGateway risk;
    risk.setMarketHealthy(true);
    ASSERT_EQ(risk.reserve({1,Side::Sell,100,5,0}), RiskDecision::Approved);
    EXPECT_TRUE(risk.applyFill({1,1,101,5}));
    EXPECT_FALSE(risk.applyFill({1,1,101,5}));
    EXPECT_THROW(risk.applyFill({1,1,102,5}), std::invalid_argument);
    EXPECT_EQ(risk.position(), -5);
    EXPECT_EQ(risk.cashTicks(), 505);
}

TEST(Risk, InvalidFillDoesNotChangeLedger) {
    RiskGateway risk;
    risk.setMarketHealthy(true);
    risk.reserve({1,Side::Buy,100,5,0});
    EXPECT_THROW(risk.applyFill({1,1,101,1}), std::invalid_argument);
    EXPECT_THROW(risk.applyFill({1,1,100,6}), std::invalid_argument);
    EXPECT_THROW(risk.applyFill({1,999,100,1}), std::invalid_argument);
    EXPECT_EQ(risk.position(), 0);
    EXPECT_EQ(risk.cashTicks(), 0);
    EXPECT_EQ(risk.reservedBuys(), 5);
}

TEST(Risk, FillArithmeticOverflowIsRejectedBeforeMutation) {
    RiskGateway risk;
    risk.setMarketHealthy(true);
    risk.reserve({1,Side::Sell,1,2,0});
    const auto max = std::numeric_limits<std::int64_t>::max();
    EXPECT_THROW(risk.applyFill({1,1,max,2}), std::overflow_error);
    EXPECT_EQ(risk.reservedSells(), 2);
    EXPECT_TRUE(risk.applyFill({1,1,max,1}));
    EXPECT_THROW(risk.applyFill({2,1,1,1}), std::overflow_error);
    EXPECT_EQ(risk.cashTicks(), max);
    EXPECT_EQ(risk.position(), -1);
    EXPECT_EQ(risk.reservedSells(), 1);
}

TEST(Feed, GapsRequireExplicitSufficientRecovery) {
    SequenceGate gate;
    gate.synchronize(1);
    EXPECT_EQ(gate.accept(1), FeedResult::Applied);
    EXPECT_EQ(gate.accept(1), FeedResult::Duplicate);
    EXPECT_EQ(gate.accept(3), FeedResult::Gap);
    EXPECT_FALSE(gate.healthy());
    EXPECT_EQ(gate.accept(2), FeedResult::Blocked);
    EXPECT_THROW(gate.synchronize(3), std::invalid_argument);
    gate.synchronize(4);
    EXPECT_TRUE(gate.healthy());
    EXPECT_EQ(gate.accept(4), FeedResult::Applied);
}

TEST(Feed, StartupAndSequenceBoundaries) {
    SequenceGate gate;
    EXPECT_THROW(gate.synchronize(0), std::invalid_argument);
    EXPECT_THROW(gate.synchronize(std::numeric_limits<std::uint64_t>::max()), std::invalid_argument);
    EXPECT_FALSE(gate.healthy());
    EXPECT_EQ(gate.accept(1), FeedResult::Blocked);
    EXPECT_THROW(gate.synchronize(1), std::invalid_argument);
    gate.synchronize(2);
    EXPECT_THROW(gate.accept(0), std::invalid_argument);
    EXPECT_THROW(gate.accept(std::numeric_limits<std::uint64_t>::max()), std::invalid_argument);
    EXPECT_EQ(gate.expected(), 2U);
}

TEST(Scheduler, EqualTimesUseAcceptanceOrder) {
    Scheduler scheduler;
    std::vector<int> order;
    scheduler.at(10,[&] { order.push_back(1); scheduler.at(10,[&] { order.push_back(3); }); });
    scheduler.at(10,[&] { order.push_back(2); });
    scheduler.run();
    EXPECT_EQ(order, (std::vector<int>{1,2,3}));
    EXPECT_EQ(scheduler.now(), 10U);
    EXPECT_THROW(scheduler.at(9,[] {}), std::invalid_argument);
}

TEST(Simulation, RepeatedScenarioMatchesEveryAuditRowAndFinalState) {
    EXPECT_EQ(runDemo(42), runDemo(42));
    EXPECT_NE(runDemo(42), runDemo(43));
}

TEST(Simulation, GapCancelFillRaceAndRecoveryHaveExpectedEffects) {
    const auto result = runDemo(42);
    EXPECT_EQ(result.remainingReservations, 0U);
    ASSERT_EQ(result.book.size(), 2U);
    bool gap = false, recovered = false, race = false, blocked = false, duplicate = false;
    for (const auto& row : result.audit) {
        if (row.kind == "feed_gap") gap = true;
        if (row.kind == "feed_recovered") recovered = true;
        if (gap && !recovered && row.kind == "risk_decision") {
            EXPECT_EQ(row.detail, "stale_market"); blocked = true;
        }
        if (gap && !recovered && row.kind == "strategy_fill") race = true;
        if (row.kind == "duplicate_fill_ignored") duplicate = true;
    }
    EXPECT_TRUE(gap && recovered && race && blocked && duplicate);
    std::mt19937_64 rng(42); rng();
    const auto sold = static_cast<std::int64_t>(4 + rng() % 4 + 2);
    EXPECT_EQ(result.position, 10 - sold);
    const auto bid = 10000 - std::clamp(-sold / 4, std::int64_t{-3}, std::int64_t{3}) - 5;
    EXPECT_EQ(result.cashTicks, sold * 10005 - 10 * bid);
    EXPECT_EQ(result.tradedQuantity, static_cast<std::uint64_t>(sold + 12));
}

TEST(Statistics, NearestRankQuantilesAndEmptyInput) {
    std::vector<std::uint64_t> values;
    for (std::uint64_t i = 1; i <= 1000; ++i) values.push_back(i);
    const auto result = latencyStats(values);
    EXPECT_EQ(result.p50, 500U);
    EXPECT_EQ(result.p95, 950U);
    EXPECT_EQ(result.p99, 990U);
    EXPECT_EQ(result.p999, 999U);
    EXPECT_EQ(result.maximum, 1000U);
    EXPECT_EQ(latencyStats({4}).p999, 4U);
    EXPECT_THROW(latencyStats({}), std::invalid_argument);
}
