#include "FeedStudy.hpp"

#include "Itch.hpp"
#include "QuotePolicy.hpp"
#include "RiskGateway.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace quant {
namespace {

using Bytes = std::vector<std::uint8_t>;
using Clock = std::chrono::steady_clock;
constexpr std::string_view session = "SIMFEED001";
constexpr std::uint64_t fnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t fnvPrime = 1099511628211ULL;
constexpr std::size_t warmupEvents = 1000;

void put(Bytes& bytes, std::size_t offset, std::size_t width, std::uint64_t value) {
    for (std::size_t i = 0; i < width; ++i)
        bytes.at(offset + i) = static_cast<std::uint8_t>(value >> (8U * (width - i - 1U)));
}

void append(Bytes& bytes, std::size_t width, std::uint64_t value) {
    const auto offset = bytes.size();
    bytes.resize(offset + width);
    put(bytes, offset, width, value);
}

void copyText(Bytes& bytes, std::size_t offset, std::string_view text) {
    if (offset + text.size() > bytes.size()) throw std::logic_error("wire field outside payload");
    std::copy(text.begin(), text.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset));
}

Bytes systemMessage(std::uint16_t tracking, std::uint64_t timeNs, char event) {
    Bytes p(12, 0);
    p[0] = 'S'; put(p, 3, 2, tracking); put(p, 5, 6, timeNs); p[11] = static_cast<std::uint8_t>(event);
    return p;
}

Bytes directoryMessage(std::uint16_t tracking, std::uint64_t timeNs) {
    Bytes p(39, 0);
    p[0] = 'R'; put(p, 1, 2, 1); put(p, 3, 2, tracking); put(p, 5, 6, timeNs);
    copyText(p, 11, "SIM     ");
    p[19] = 'Q'; p[20] = 'N'; put(p, 21, 4, 100); p[25] = 'N'; p[26] = 'C';
    copyText(p, 27, "  "); p[29] = 'T'; p[30] = 'N'; p[31] = 'N'; p[32] = '1';
    p[33] = 'N'; put(p, 34, 4, 1); p[38] = 'N';
    return p;
}

Bytes statusMessage(std::uint16_t tracking, std::uint64_t timeNs) {
    Bytes p(25, static_cast<std::uint8_t>(' '));
    p[0] = 'H'; put(p, 1, 2, 1); put(p, 3, 2, tracking); put(p, 5, 6, timeNs);
    copyText(p, 11, "SIM     "); p[19] = 'T';
    return p;
}

Bytes addMessage(std::uint64_t id, char side, std::uint32_t quantity,
                 std::uint32_t price, std::uint16_t tracking, std::uint64_t timeNs) {
    Bytes p(36, 0);
    p[0] = 'A'; put(p, 1, 2, 1); put(p, 3, 2, tracking); put(p, 5, 6, timeNs);
    put(p, 11, 8, id); p[19] = static_cast<std::uint8_t>(side); put(p, 20, 4, quantity);
    copyText(p, 24, "SIM     "); put(p, 32, 4, price);
    return p;
}

Bytes deleteMessage(std::uint64_t id, std::uint16_t tracking, std::uint64_t timeNs) {
    Bytes p(19, 0);
    p[0] = 'D'; put(p, 1, 2, 1); put(p, 3, 2, tracking); put(p, 5, 6, timeNs);
    put(p, 11, 8, id);
    return p;
}

Bytes packet(std::uint64_t sequence, const std::vector<Bytes>& messages) {
    if (messages.empty() || messages.size() >= 65535) throw std::invalid_argument("invalid message count");
    Bytes bytes(20, 0);
    copyText(bytes, 0, session);
    put(bytes, 10, 8, sequence); put(bytes, 18, 2, messages.size());
    for (const auto& message : messages) {
        if (message.empty() || message.size() >= 65536) throw std::invalid_argument("invalid ITCH payload size");
        append(bytes, 2, message.size());
        bytes.insert(bytes.end(), message.begin(), message.end());
    }
    return bytes;
}

std::uint64_t splitmix(std::uint64_t value) {
    value += 0x9e3779b97f4a7c15ULL;
    value = (value ^ (value >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27U)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31U);
}

void hashBytes(std::uint64_t& hash, const Bytes& bytes) {
    for (const auto byte : bytes) { hash ^= byte; hash *= fnvPrime; }
}

struct Sample {
    std::uint64_t feedNs{}, policyNs{}, riskNs{}, totalNs{};
    std::int64_t fair{}, bid{}, ask{};
};

Json quantiles(const std::vector<std::uint64_t>& values) {
    auto sorted = values;
    std::sort(sorted.begin(), sorted.end());
    const auto at = [&](double probability) {
        const auto rank = static_cast<std::size_t>(std::ceil(probability * static_cast<double>(sorted.size())));
        return sorted.at(std::max<std::size_t>(1, rank) - 1);
    };
    return {{"p50_ns", at(0.50)}, {"p95_ns", at(0.95)}, {"p99_ns", at(0.99)},
            {"p99_9_ns", at(0.999)}, {"max_ns", sorted.back()}};
}

void writeJson(const std::filesystem::path& path, const Json& value) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("cannot create feed study report: " + path.string());
    out << value.dump(2) << '\n';
    out.close();
    if (!out) throw std::runtime_error("failed writing feed study report: " + path.string());
}

std::string compilerName() {
#if defined(__clang__)
    return std::string("Clang ") + __clang_version__;
#elif defined(__GNUC__)
    return std::string("GCC ") + __VERSION__;
#elif defined(_MSC_VER)
    return std::string("MSVC ") + std::to_string(_MSC_VER);
#else
    return "unknown";
#endif
}

std::string operatingSystem() {
#if defined(_WIN32)
    return "Windows";
#elif defined(__linux__)
    return "Linux";
#elif defined(__APPLE__)
    return "macOS";
#else
    return "unknown";
#endif
}

} // namespace

void runFeedStudy(std::size_t events, std::uint64_t seed, const std::filesystem::path& directory) {
    if (!events || events > 1'000'000) throw std::invalid_argument("feed study events must be between 1 and 1000000");
    std::filesystem::create_directories(directory);

    itch::MoldItchFeed feed;
    const auto startup = packet(1, {
        systemMessage(1, 1, 'O'), directoryMessage(2, 2), statusMessage(3, 3),
        systemMessage(4, 4, 'Q'), addMessage(1001, 'B', 60, 999990, 5, 5),
        addMessage(1002, 'S', 40, 1000010, 6, 6)});
    feed.ingest(std::span<const std::uint8_t>(startup.data(), startup.size()));
    if (!feed.healthy() || !feed.freshOrderAllowed(1))
        throw std::logic_error("synthetic feed bootstrap did not reach a healthy tradable state");

    RiskGateway risk(RiskLimits{5, 100, 2'000'000'000});
    risk.setMarketHealthy(true);
    std::uint64_t bidId = 1001, askId = 1002, nextMarketId = 1003, nextClientId = 1;
    const auto process = [&](std::size_t index, bool measured, std::uint64_t& hash,
                             std::vector<Sample>& samples) {
        const auto random = splitmix(seed ^ static_cast<std::uint64_t>(index));
        const auto bidQty = static_cast<std::uint32_t>(1 + (random % 100));
        const auto askQty = static_cast<std::uint32_t>(1 + ((random >> 16U) % 100));
        const auto bidPrice = static_cast<std::uint32_t>(999990 + ((random >> 32U) % 9));
        const auto askPrice = static_cast<std::uint32_t>(1000010 + ((random >> 40U) % 9));
        const auto time = static_cast<std::uint64_t>(7 + index * 4);
        const auto firstTracking = static_cast<std::uint16_t>((time % 65535) + 1);
        const auto bytes = packet(feed.nextSequence(), {
            deleteMessage(bidId, firstTracking, time),
            addMessage(nextMarketId, 'B', bidQty, bidPrice, static_cast<std::uint16_t>(firstTracking + 1), time + 1),
            deleteMessage(askId, static_cast<std::uint16_t>(firstTracking + 2), time + 2),
            addMessage(nextMarketId + 1, 'S', askQty, askPrice, static_cast<std::uint16_t>(firstTracking + 3), time + 3)});
        if (measured) hashBytes(hash, bytes);

        const auto totalStart = measured ? Clock::now() : Clock::time_point{};
        const auto feedStart = measured ? Clock::now() : Clock::time_point{};
        const auto update = feed.ingest(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
        const auto feedEnd = measured ? Clock::now() : Clock::time_point{};
        if (update.gap || update.applied != 4 || !feed.freshOrderAllowed(1))
            throw std::logic_error("feed study encountered an unexpected sequence or market-health state");

        const auto policyStart = measured ? Clock::now() : Clock::time_point{};
        const auto bids = feed.book().bidLevels(1);
        const auto asks = feed.book().askLevels(1);
        if (bids.empty() || asks.empty()) throw std::logic_error("feed study book lost its top of book");
        const TopOfBookInputs top{bids.front().priceTicks, asks.front().priceTicks,
                                  bids.front().quantity, asks.front().quantity};
        const auto decision = computeQuotePolicy("microprice", top, risk.position(), 2, 1,
                                                  nextClientId, time);
        const auto policyEnd = measured ? Clock::now() : Clock::time_point{};
        if (!decision) throw std::logic_error("feed study quote policy rejected a valid book");

        const auto riskStart = measured ? Clock::now() : Clock::time_point{};
        const auto buyResult = risk.reserve(decision->bid);
        const auto sellResult = risk.reserve(decision->ask);
        if (buyResult != RiskDecision::Approved || sellResult != RiskDecision::Approved) {
            if (buyResult == RiskDecision::Approved) risk.acknowledgeCancel(decision->bid.id);
            if (sellResult == RiskDecision::Approved) risk.acknowledgeCancel(decision->ask.id);
            throw std::logic_error("pre-trade risk rejected a valid, bounded synthetic quote");
        }
        if (!risk.acknowledgeCancel(decision->bid.id) || !risk.acknowledgeCancel(decision->ask.id))
            throw std::logic_error("risk reservation cleanup failed");
        const auto riskEnd = measured ? Clock::now() : Clock::time_point{};
        const auto totalEnd = measured ? Clock::now() : Clock::time_point{};
        if (measured) {
            samples.push_back({
                static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(feedEnd-feedStart).count()),
                static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(policyEnd-policyStart).count()),
                static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(riskEnd-riskStart).count()),
                static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(totalEnd-totalStart).count()),
                decision->fairPriceTicks, decision->bid.priceTicks, decision->ask.priceTicks});
        }
        bidId = nextMarketId;
        askId = nextMarketId + 1;
        nextMarketId += 2;
        nextClientId += 2;
    };

    std::uint64_t ignoredHash = fnvOffset;
    std::vector<Sample> ignoredSamples;
    ignoredSamples.reserve(warmupEvents);
    for (std::size_t i = 0; i < warmupEvents; ++i) process(i, false, ignoredHash, ignoredSamples);

    std::vector<Sample> samples;
    samples.reserve(events);
    std::uint64_t workloadHash = fnvOffset;
    for (std::size_t i = 0; i < events; ++i) process(warmupEvents + i, true, workloadHash, samples);

    std::vector<std::uint64_t> feedTimes, policyTimes, riskTimes, totalTimes;
    feedTimes.reserve(events); policyTimes.reserve(events); riskTimes.reserve(events); totalTimes.reserve(events);
    std::uint64_t sumTotal = 0;
    for (const auto& sample : samples) {
        feedTimes.push_back(sample.feedNs); policyTimes.push_back(sample.policyNs);
        riskTimes.push_back(sample.riskNs); totalTimes.push_back(sample.totalNs);
        sumTotal += sample.totalNs;
    }

    const auto csvPath = directory / "feed_to_decision_samples.csv";
    std::ofstream csv(csvPath, std::ios::binary | std::ios::trunc);
    if (!csv) throw std::runtime_error("cannot create raw feed study samples: " + csvPath.string());
    csv << "event,feed_ingest_ns,book_and_quote_policy_ns,risk_reserve_and_release_ns,feed_to_risk_ns,fair_price_ticks,bid_price_ticks,ask_price_ticks\n";
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto& row = samples[i];
        csv << i << ',' << row.feedNs << ',' << row.policyNs << ',' << row.riskNs << ',' << row.totalNs
            << ',' << row.fair << ',' << row.bid << ',' << row.ask << '\n';
    }
    csv.close();
    if (!csv) throw std::runtime_error("failed writing raw feed study samples: " + csvPath.string());

    const auto capacity = sumTotal ? static_cast<double>(events) * 1.0e9 / static_cast<double>(sumTotal) : 0.0;
    std::ostringstream hashText;
    hashText << std::hex << std::setfill('0') << std::setw(16) << workloadHash;
    Json report{
        {"schema_version", 1}, {"mode", "synthetic_feed_to_decision"},
        {"environment", {{"os", operatingSystem()}, {"compiler", compilerName()},
            {"build_type", QUANT_BUILD_TYPE}, {"source_hash", QUANT_SOURCE_HASH},
            {"hardware_concurrency", std::thread::hardware_concurrency()}, {"steady_clock_is_steady", Clock::is_steady}}},
        {"workload", {{"seed", seed}, {"measured_events", events}, {"warmup_events", warmupEvents},
            {"update_messages_per_event", 4}, {"book_live_orders", 2}, {"strategy", "microprice_inventory_skew"},
            {"price_scale", itch::priceScale}, {"update_trace_fnv1a64", hashText.str()}}},
        {"timing_boundary", {
            {"feed_ingest", "MoldUDP64 framing and sequence handling, transactional copy, ITCH decode, and four reconstruction mutations"},
            {"book_and_quote_policy", "aggregate reconstructed top levels and compute shared microprice/inventory-skew bid and ask"},
            {"risk", "reserve both quote sides and acknowledge local cancellation of both reservations"},
            {"feed_to_risk", "one steady-clock interval from immediately before ingest through completion of risk reservation cleanup"},
            {"excluded", Json::array({"packet construction and input delivery", "socket and kernel/network path", "exchange and venue response", "CSV/JSON writing", "startup and warmup"})},
            {"quantile_method", "nearest rank"}, {"clock_instrumentation", "steady_clock reads bracket each stage and the full event; this overhead is included"}}},
        {"results", {{"feed_ingest", quantiles(feedTimes)}, {"book_and_quote_policy", quantiles(policyTimes)},
            {"risk_reserve_and_release", quantiles(riskTimes)}, {"feed_to_risk", quantiles(totalTimes)},
            {"service_capacity_events_per_second_from_sum_of_event_intervals", capacity},
            {"sum_of_event_intervals_ns", sumTotal}}},
        {"validation", {{"feed_healthy_at_end", feed.healthy()}, {"next_sequence", feed.nextSequence()},
            {"reconstruction_message_count", feed.book().messageCount()}, {"live_orders_at_end", feed.book().liveOrderCount()},
            {"risk_reservations_at_end", risk.outstanding().size()}, {"all_quotes_approved", true}}},
        {"raw_samples", csvPath.filename().string()},
        {"limitations", Json::array({
            "Synthetic single-instrument messages and a local in-process replay; no exchange feed or live market data.",
            "This is software replay feed-to-risk-decision service time, not wire-to-wire or tick-to-order latency.",
            "The reconstructed book transactionally copies current state for each datagram; this is part of the measured implementation.",
            "Single-run event quantiles are descriptive; compare independent process-level summaries and inspect raw samples.",
            "Host affinity, CPU power state, virtualization, thermal state, and background load are uncontrolled.",
            "Synthetic quote outputs are not a profitable or calibrated trading strategy."})}
    };
    writeJson(directory / "feed_to_decision_report.json", report);
    std::cout << report.at("results").dump(2) << '\n'
              << "report=" << (directory / "feed_to_decision_report.json").string() << '\n';
}

} // namespace quant
