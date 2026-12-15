#include "Experiments.hpp"
#include "Json.hpp"
#include "ReferenceBook.hpp"
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <fstream>
#include <random>
#include <sstream>

namespace {
using namespace quant;

void checkBooks(const PooledOrderBook& pool, const OrderBook& baseline, const ReferenceBook& reference) {
    EXPECT_EQ(pool.snapshot(), reference.snapshot());
    EXPECT_EQ(pool.snapshot(), baseline.snapshot());
    EXPECT_EQ(pool.totalTradedQuantity(), reference.totalTradedQuantity());
    EXPECT_EQ(pool.totalTradedQuantity(), baseline.totalTradedQuantity());
    EXPECT_EQ(pool.liveOrderCount(), baseline.liveOrderCount());
    EXPECT_EQ(pool.top(), baseline.top());
    EXPECT_EQ(pool.bidLevels(7), baseline.bidLevels(7));
    EXPECT_EQ(pool.askLevels(7), baseline.askLevels(7));
    EXPECT_EQ(pool.stateHash(), baseline.stateHash());
    EXPECT_FALSE(pool.invariantViolation());
    for (const auto& order : reference.snapshot()) EXPECT_EQ(pool.find(order.id), std::optional<Order>(order));
}

TEST(PooledBook, CancellationPreservesFifoAndTimestampDoesNotSetPriority) {
    PooledOrderBook pool(8);
    OrderBook baseline;
    ReferenceBook reference;
    const std::vector<InputEvent> events{
        {EventKind::Submit, {1, Side::Sell, 100, 5, 100}},
        {EventKind::Submit, {2, Side::Sell, 100, 5, 1}},
        {EventKind::Submit, {3, Side::Sell, 100, 5, 0}},
        {EventKind::Cancel, {2}},
        {EventKind::Submit, {4, Side::Sell, 99, 2, 50}},
        {EventKind::Submit, {5, Side::Buy, 100, 9, 0}},
    };
    EventOutcome last;
    for (const auto& event : events) {
        last = applyEvent(pool, event);
        EXPECT_EQ(last, applyEvent(baseline, event));
        EXPECT_EQ(last, applyEvent(reference, event));
        checkBooks(pool, baseline, reference);
    }
    const std::vector<Trade> expected{{5, 4, 99, 2}, {5, 1, 100, 5}, {5, 3, 100, 2}};
    EXPECT_EQ(last.report.trades, expected);
    EXPECT_FALSE(pool.find(2));
    EXPECT_FALSE(pool.cancel(2));
    EXPECT_TRUE(pool.cancel(3));
    EXPECT_EQ(pool.liveOrderCount(), 0U);
    EXPECT_FALSE(pool.invariantViolation());
}

TEST(PooledBook, ReplaceAlwaysLosesPriorityAndCanCrossAtFullCapacity) {
    PooledOrderBook pool(3);
    OrderBook baseline;
    ReferenceBook reference;
    const std::vector<InputEvent> events{
        {EventKind::Submit, {1, Side::Buy, 99, 4, 1}},
        {EventKind::Submit, {2, Side::Buy, 99, 4, 2}},
        {EventKind::Submit, {3, Side::Sell, 101, 3, 3}},
        {EventKind::Replace, {1, Side::Buy, 99, 2, 0}},
        {EventKind::Submit, {4, Side::Sell, 0, 5, 4}, OrderType::Market},
        {EventKind::Replace, {1, Side::Buy, 101, 6, 5}},
        {EventKind::Replace, {1, Side::Buy, 98, 1, 6}},
        {EventKind::Replace, {1, Side::Buy, -1, 1, 7}},
        {EventKind::Replace, {999, Side::Buy, -1, 0, 8}},
    };
    for (const auto& event : events) {
        const auto actual = applyEvent(pool, event);
        EXPECT_EQ(actual, applyEvent(baseline, event));
        EXPECT_EQ(actual, applyEvent(reference, event));
        if (event.order.id == 4) {
            ASSERT_EQ(actual.report.trades.size(), 2U);
            EXPECT_EQ(actual.report.trades[0].restingId, 2U);
            EXPECT_EQ(actual.report.trades[1].restingId, 1U);
        }
        checkBooks(pool, baseline, reference);
    }
}

TEST(PooledBook, ExhaustionFailsBeforeMutationAndFreedSlotsAreReusable) {
    EXPECT_THROW(PooledOrderBook(0), std::invalid_argument);
    PooledOrderBook pool(1);
    pool.submit({1, Side::Sell, 100, 5, 0});
    const auto before = pool.snapshot();
    EXPECT_THROW(pool.submit({2, Side::Buy, 99, 5, 1}), PoolExhausted);
    EXPECT_EQ(pool.snapshot(), before);
    EXPECT_EQ(pool.totalTradedQuantity(), 0U);
    EXPECT_EQ(pool.resources().exhaustionRejections, 1U);
    EXPECT_THROW(pool.replace(1, 0, 4, 0), std::invalid_argument);
    EXPECT_THROW(pool.submit({1, Side::Buy, 100, 1, 0}), std::invalid_argument);
    EXPECT_EQ(pool.snapshot(), before);
    const auto crossing = pool.submit({2, Side::Buy, 100, 8, 1});
    EXPECT_EQ(crossing.filledQuantity, 5U);
    EXPECT_EQ(crossing.restingQuantity, 3U);
    EXPECT_EQ(pool.find(2)->quantity, 3U);
    ASSERT_TRUE(pool.replace(2, 99, 3, 2));
    EXPECT_TRUE(pool.cancel(2));
    for (std::uint64_t id = 3; id < 1003; ++id) {
        pool.submit({id, Side::Buy, 99, 1, id});
        ASSERT_TRUE(pool.cancel(id));
        ASSERT_FALSE(pool.invariantViolation());
    }
    EXPECT_EQ(pool.resources().peakLiveSlots, 1U);
    EXPECT_EQ(pool.resources().slotAcquisitions, pool.resources().slotReleases);
    EXPECT_GT(pool.resources().allocationCalls, 0U);
    EXPECT_GT(pool.resources().reportBufferAllocations, 0U);
}

TEST(PooledBook, FullPoolAllowsNonRestingOrdersAndPartialMarketFills) {
    PooledOrderBook pool(1);
    OrderBook baseline;
    ReferenceBook reference;
    const std::vector<InputEvent> events{
        {EventKind::Submit, {1, Side::Sell, 100, 10, 0}},
        {EventKind::Submit, {2, Side::Buy, 99, 30, 0}, OrderType::Limit, TimeInForce::IOC},
        {EventKind::Submit, {3, Side::Buy, 0, 4, 0}, OrderType::Market},
        {EventKind::Submit, {4, Side::Buy, 0, 20, 0}, OrderType::Market, TimeInForce::IOC},
        {EventKind::Submit, {5, Side::Buy, 0, 20, 0}, OrderType::Market},
    };
    for (const auto& event : events) {
        const auto actual = applyEvent(pool, event);
        EXPECT_EQ(actual, applyEvent(baseline, event));
        EXPECT_EQ(actual, applyEvent(reference, event));
        checkBooks(pool, baseline, reference);
    }
    EXPECT_EQ(pool.resources().exhaustionRejections, 0U);
}

TEST(PooledBook, RandomizedFullReportsAndSnapshotsMatchTwoIndependentBooks) {
    for (std::uint64_t seed = 0; seed < 16; ++seed) {
        PooledOrderBook pool(2048);
        OrderBook baseline;
        ReferenceBook reference;
        auto events = makeWorkload(2048, seed, true);
        std::mt19937_64 rng(seed);
        for (std::size_t i = 0; i < events.size(); ++i) {
            SCOPED_TRACE("seed=" + std::to_string(seed) + " event=" + std::to_string(i));
            // Exercise live cancellations/replacements as well as the generator's misses.
            if (i % 3 == 0 && events[i].kind != EventKind::Submit) {
                const auto state = reference.snapshot();
                if (!state.empty()) events[i].order.id = state[rng() % state.size()].id;
            }
            const auto actual = applyEvent(pool, events[i]);
            ASSERT_EQ(actual, applyEvent(baseline, events[i]));
            ASSERT_EQ(actual, applyEvent(reference, events[i]));
            checkBooks(pool, baseline, reference);
        }
    }
}

void checkCommunication(const std::vector<InputEvent>& inputs, CommunicationVariant variant, CommunicationConfig config) {
    ReferenceBook reference;
    std::vector<EventOutcome> expected;
    for (const auto& event : inputs) expected.push_back(applyEvent(reference, event));
    const auto run = runCommunicationWorkload(inputs, variant, config);
    EXPECT_EQ(run.outcomes, expected);
    EXPECT_EQ(run.finalState, reference.snapshot());
    EXPECT_EQ(run.tradedQuantity, reference.totalTradedQuantity());
    EXPECT_EQ(run.serviced, inputs.size());
    EXPECT_EQ(run.samples.size(), inputs.size());
    EXPECT_EQ(run.elapsedNs, run.samples.back().finishNs);
    EXPECT_LE(run.maxDepth, config.capacity);
    std::size_t rejected = 0, backpressure = 0, attempts = 0;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const auto& sample = run.samples[i];
        EXPECT_EQ(sample.scheduledNs, i * config.arrivalIntervalNs);
        EXPECT_LE(sample.scheduledNs, sample.startNs);
        EXPECT_LE(sample.startNs, sample.finishNs);
        if (i) { EXPECT_LE(run.samples[i - 1].finishNs, sample.startNs); }
        rejected += expected[i].rejected;
        backpressure += sample.backpressureAttempts != 0;
        attempts += sample.backpressureAttempts;
    }
    EXPECT_EQ(run.rejected, rejected);
    EXPECT_EQ(run.backpressureEvents, backpressure);
    EXPECT_EQ(run.backpressureAttempts, attempts);
    if (variant != CommunicationVariant::SingleThread) {
        EXPECT_GE(run.queueStorageCapacity, config.capacity);
        if (config.prefillBeforeConsumer && inputs.size() > config.capacity) {
            EXPECT_EQ(run.maxDepth, config.capacity);
            EXPECT_GT(run.backpressureEvents, 0U);
            EXPECT_GT(run.backpressureAttempts, 0U);
        }
    } else {
        EXPECT_EQ(run.maxDepth, 0U);
        EXPECT_EQ(run.backpressureAttempts, 0U);
    }
}

TEST(Communication, TinyBoundedQueuesSaturateAndDeliverEveryOutcomeInOrder) {
    const auto inputs = makeWorkload(8192, 912, true);
    for (const auto variant : {CommunicationVariant::SingleThread, CommunicationVariant::MutexQueue,
                               CommunicationVariant::ReaderWriterQueue}) {
        for (const std::size_t capacity : {1U, 3U, 64U}) checkCommunication(inputs, variant, {capacity, 0, true});
    }
}

TEST(Communication, ScheduledArrivalsAndShortPrefillDrainWithoutDeadlock) {
    for (const auto variant : {CommunicationVariant::SingleThread, CommunicationVariant::MutexQueue,
                               CommunicationVariant::ReaderWriterQueue}) {
        checkCommunication(makeWorkload(1000, 31, true), variant, {4, 1000, false});
        checkCommunication(makeWorkload(1, 31, true), variant, {8, 0, true});
    }
}

TEST(Communication, RejectsUnboundedOrInvalidConfigurations) {
    const auto inputs = makeWorkload(2, 42);
    EXPECT_THROW(runCommunicationWorkload({}, CommunicationVariant::SingleThread), std::invalid_argument);
    EXPECT_THROW(runCommunicationWorkload(inputs, CommunicationVariant::MutexQueue, {0}), std::invalid_argument);
    EXPECT_THROW(runCommunicationWorkload(inputs, CommunicationVariant::ReaderWriterQueue, {2'000'001}), std::invalid_argument);
    EXPECT_THROW(runCommunicationWorkload(inputs, CommunicationVariant::SingleThread, {1, 1'000'001}), std::invalid_argument);
    EXPECT_THROW(runCommunicationWorkload(inputs, static_cast<CommunicationVariant>(99)), std::invalid_argument);
}

std::vector<std::uint64_t> csvNumbers(const std::string& line) {
    std::istringstream stream(line);
    std::string cell;
    std::vector<std::uint64_t> result;
    while (std::getline(stream, cell, ',')) result.push_back(std::stoull(cell));
    return result;
}

TEST(Experiments, PublishesTwoValidatedComparisonsWithAuditableRawSamples) {
    static std::atomic<unsigned> sequence{0};
    const auto token = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto directory = std::filesystem::temp_directory_path() /
        ("quant-performance-" + std::to_string(token) + "-" + std::to_string(sequence++));
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
    } cleanup{directory};
    EXPECT_THROW(runExperiments(64, 42, 4, directory), std::invalid_argument);
    ASSERT_NO_THROW(runExperiments(512, 42, 5, directory));
    std::ifstream source(directory / "experiments.json");
    const auto document = Json::parse(source);
    EXPECT_EQ(document.at("schema_version"), 1);
    EXPECT_EQ(document.at("mode"), "measured");
    EXPECT_EQ(document.at("config").at("repetitions"), 5);
    ASSERT_EQ(document.at("comparisons").size(), 2U);
    EXPECT_EQ(document["comparisons"][0]["name"], "storage");
    EXPECT_EQ(document["comparisons"][0]["rows"].size(), 10U);
    EXPECT_EQ(document["comparisons"][1]["name"], "communication");
    EXPECT_EQ(document["comparisons"][1]["rows"].size(), 15U);
    EXPECT_NE(document["comparisons"][0]["rows"][0]["variant"], document["comparisons"][0]["rows"][2]["variant"]);
    ReferenceBook reference;
    std::vector<EventOutcome> expected;
    for (const auto& event : makeWorkload(512, 42, true)) expected.push_back(applyEvent(reference, event));
    for (const auto& comparison : document["comparisons"]) {
        for (const auto& row : comparison["rows"]) {
            EXPECT_EQ(row["state_equal"], true);
            EXPECT_EQ(row["all_reports_equal"], true);
            EXPECT_EQ(row["events"], 512);
            EXPECT_EQ(row["serviced"], 512);
            EXPECT_EQ(row["dropped"], 0);
            EXPECT_GT(row["throughput"].get<double>(), 0.0);
            std::ifstream manifestFile(directory / row["manifest_file"].get<std::string>());
            const auto manifest = Json::parse(manifestFile);
            EXPECT_EQ(manifest["row"], row);
            std::ifstream samples(directory / row["samples_file"].get<std::string>());
            std::string line;
            ASSERT_TRUE(static_cast<bool>(std::getline(samples, line)));
            std::size_t count = 0;
            while (std::getline(samples, line)) {
                const auto values = csvNumbers(line);
                ASSERT_EQ(values.size(), 14U);
                ASSERT_LT(count, expected.size());
                EXPECT_EQ(values[0], count);
                EXPECT_EQ(values[1], 0U);
                EXPECT_LE(values[2], values[3]);
                EXPECT_EQ(values[4], values[3] - values[2]);
                EXPECT_EQ(values[5], values[2] - values[1]);
                EXPECT_EQ(values[6], values[4] + values[5]);
                EXPECT_EQ(values[7], expected[count].rejected);
                EXPECT_EQ(values[8], expected[count].affected);
                EXPECT_EQ(values[9], expected[count].report.filledQuantity);
                EXPECT_EQ(values[10], expected[count].report.restingQuantity);
                EXPECT_EQ(values[11], expected[count].report.canceledQuantity);
                EXPECT_EQ(values[12], expected[count].report.trades.size());
                ++count;
            }
            EXPECT_EQ(count, expected.size());
            std::ifstream trades(directory / row["trades_file"].get<std::string>());
            ASSERT_TRUE(static_cast<bool>(std::getline(trades, line)));
            std::vector<std::vector<Trade>> actualTrades(expected.size());
            while (std::getline(trades, line)) {
                const auto values = csvNumbers(line);
                ASSERT_EQ(values.size(), 6U);
                ASSERT_LT(values[0], actualTrades.size());
                EXPECT_EQ(values[1], actualTrades[values[0]].size());
                actualTrades[values[0]].push_back({values[2], values[3], static_cast<std::int64_t>(values[4]),
                                                 static_cast<std::uint32_t>(values[5])});
            }
            for (std::size_t i = 0; i < expected.size(); ++i) EXPECT_EQ(actualTrades[i], expected[i].report.trades);
            std::ifstream states(directory / row["state_file"].get<std::string>());
            ASSERT_TRUE(static_cast<bool>(std::getline(states, line)));
            std::vector<Order> actualState;
            while (std::getline(states, line)) {
                const auto values = csvNumbers(line);
                ASSERT_EQ(values.size(), 6U);
                EXPECT_EQ(values[0], actualState.size());
                actualState.push_back({values[1], static_cast<Side>(values[2]), static_cast<std::int64_t>(values[3]),
                                       static_cast<std::uint32_t>(values[4]), values[5]});
            }
            EXPECT_EQ(actualState, reference.snapshot());
            EXPECT_EQ(row["traded_quantity"], reference.totalTradedQuantity());
            if (row["variant"] == "fixed_slot_pool") {
                EXPECT_GT(row["allocations"].get<std::size_t>(), 0U);
                EXPECT_LE(row["resources_after"]["peak_live_slots"], row["resources_after"]["capacity"]);
            } else EXPECT_TRUE(row["allocations"].is_null());
        }
    }
    EXPECT_THROW(runExperiments(512, 42, 5, directory), std::invalid_argument);
}

}  // namespace
