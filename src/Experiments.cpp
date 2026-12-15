#include "Experiments.hpp"
#include "Json.hpp"
#include "ReferenceBook.hpp"
#include "Statistics.hpp"
#include <readerwriterqueue.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>

#ifndef QUANT_BUILD_TYPE
#define QUANT_BUILD_TYPE "unknown"
#endif
#ifndef QUANT_SOURCE_HASH
#define QUANT_SOURCE_HASH "unknown"
#endif

namespace quant {
namespace {
using Clock = std::chrono::steady_clock;
constexpr std::size_t eventLimit = 2'000'000;
constexpr const char* queueCommit = "8b2176698e9bdaba653cdc20c32b54737a934b47";
constexpr const char* boundary =
    "service=applyEvent including validation and execution-report materialization; "
    "queue=start-scheduled; response=finish-scheduled including producer backpressure; "
    "throughput=serviced events / last finish from common epoch";

std::uint64_t nowNs(Clock::time_point epoch) {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - epoch).count());
}

void validateInputs(std::size_t count, CommunicationConfig config) {
    if (!count || count > eventLimit) throw std::invalid_argument("experiments require 1..2000000 events");
    if (!config.capacity || config.capacity > eventLimit) throw std::invalid_argument("queue capacity requires 1..2000000 slots");
    if (config.arrivalIntervalNs > 1'000'000 ||
        (count > 1 && config.arrivalIntervalNs > 30'000'000'000ULL / (count - 1)))
        throw std::invalid_argument("arrival schedule must fit 30 seconds, with interval <= 1000000 ns");
}

ExperimentRun prepareRun(std::size_t count, std::uint64_t interval) {
    ExperimentRun run;
    run.samples.resize(count);
    run.outcomes.resize(count);
    for (std::size_t i = 0; i < count; ++i) run.samples[i].scheduledNs = static_cast<std::uint64_t>(i) * interval;
    return run;
}

template<class Book>
void process(Book& book, const std::vector<InputEvent>& inputs, ExperimentRun& run,
             std::size_t i, Clock::time_point epoch) {
    auto& sample = run.samples[i];
    sample.startNs = nowNs(epoch);
    run.outcomes[i] = applyEvent(book, inputs[i]);
    sample.finishNs = nowNs(epoch);
    ++run.serviced;
    run.rejected += run.outcomes[i].rejected;
    run.unaffected += !run.outcomes[i].affected;
}

template<class Book>
void finishRun(const Book& book, ExperimentRun& run) {
    run.elapsedNs = run.samples.back().finishNs;
    run.finalState = book.snapshot();
    run.tradedQuantity = book.totalTradedQuantity();
    if (const auto error = book.invariantViolation()) throw std::logic_error("experiment book invariant: " + *error);
}

template<class Book>
ExperimentRun directRun(Book& book, const std::vector<InputEvent>& inputs, std::uint64_t interval = 0) {
    auto run = prepareRun(inputs.size(), interval);
    if constexpr (std::is_same_v<Book, PooledOrderBook>) run.initialResources = book.resources();
    const auto epoch = Clock::now();
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        while (nowNs(epoch) < run.samples[i].scheduledNs) std::this_thread::yield();
        process(book, inputs, run, i, epoch);
    }
    finishRun(book, run);
    if constexpr (std::is_same_v<Book, PooledOrderBook>) run.resources = book.resources();
    return run;
}

class MutexQueue {
public:
    explicit MutexQueue(std::size_t capacity) : slots_(capacity) {}
    bool tryPush(std::size_t value) {
        std::lock_guard lock(mutex_);
        if (size_ == slots_.size()) return false;
        slots_[(head_ + size_) % slots_.size()] = value;
        ++size_;
        return true;
    }
    bool tryPop(std::size_t& value) {
        std::lock_guard lock(mutex_);
        if (!size_) return false;
        value = slots_[head_];
        head_ = (head_ + 1) % slots_.size();
        --size_;
        return true;
    }
    std::size_t storageCapacity() const { return slots_.size(); }
private:
    std::mutex mutex_;
    std::vector<std::size_t> slots_;
    std::size_t head_{}, size_{};
};

class SpscQueue {
public:
    explicit SpscQueue(std::size_t capacity) : queue_(capacity) {}
    bool tryPush(std::size_t value) { return queue_.try_enqueue(value); }
    bool tryPop(std::size_t& value) { return queue_.try_dequeue(value); }
    std::size_t storageCapacity() const { return queue_.max_capacity(); }
private:
    moodycamel::ReaderWriterQueue<std::size_t> queue_;
};

template<class Queue>
ExperimentRun threadedRun(const std::vector<InputEvent>& inputs, CommunicationConfig config) {
    OrderBook book;
    Queue queue(config.capacity);
    auto run = prepareRun(inputs.size(), config.arrivalIntervalNs);
    run.queueStorageCapacity = queue.storageCapacity();
    std::atomic<bool> started{false}, consume{!config.prefillBeforeConsumer}, failed{false};
    std::atomic<std::size_t> occupied{0};
    Clock::time_point epoch;
    std::exception_ptr consumerFailure;
    std::jthread consumer([&] {
        try {
            while (!started.load(std::memory_order_acquire)) std::this_thread::yield();
            while (!consume.load(std::memory_order_acquire)) {
                if (failed.load(std::memory_order_acquire)) return;
                std::this_thread::yield();
            }
            for (std::size_t expected = 0; expected < inputs.size();) {
                if (failed.load(std::memory_order_acquire)) return;
                std::size_t index = 0;
                if (!queue.tryPop(index)) { std::this_thread::yield(); continue; }
                occupied.fetch_sub(1, std::memory_order_acq_rel);
                if (index != expected) throw std::logic_error("queue reordered, duplicated or lost an event");
                process(book, inputs, run, index, epoch);
                ++expected;
            }
        } catch (...) {
            consumerFailure = std::current_exception();
            failed.store(true, std::memory_order_release);
        }
    });
    epoch = Clock::now();
    started.store(true, std::memory_order_release);
    try {
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            auto& sample = run.samples[i];
            while (nowNs(epoch) < sample.scheduledNs && !failed.load(std::memory_order_acquire)) std::this_thread::yield();
            while (!failed.load(std::memory_order_acquire)) {
                bool pushed = false;
                if (occupied.load(std::memory_order_acquire) < config.capacity) {
                    // Reserve admission before publication so dequeue cannot underflow the
                    // counter. maxDepth includes this brief reserved-but-unpublished slot.
                    const auto depth = occupied.fetch_add(1, std::memory_order_acq_rel) + 1;
                    pushed = queue.tryPush(i);
                    if (pushed) run.maxDepth = std::max(run.maxDepth, depth);
                    else occupied.fetch_sub(1, std::memory_order_acq_rel);
                }
                if (pushed) break;
                ++sample.backpressureAttempts;
                ++run.backpressureAttempts;
                consume.store(true, std::memory_order_release);
                std::this_thread::yield();
            }
            run.backpressureEvents += sample.backpressureAttempts != 0;
            if (failed.load(std::memory_order_acquire)) break;
        }
        consume.store(true, std::memory_order_release);
    } catch (...) {
        failed.store(true, std::memory_order_release);
        consume.store(true, std::memory_order_release);
        consumer.join();
        throw;
    }
    consumer.join();
    if (consumerFailure) std::rethrow_exception(consumerFailure);
    if (run.serviced != inputs.size() || occupied.load() != 0) throw std::logic_error("queue did not drain completely");
    finishRun(book, run);
    return run;
}

struct Oracle {
    std::vector<EventOutcome> outcomes;
    std::vector<Order> state;
    std::uint64_t traded{};
    std::size_t poolCapacity{1};
};

Oracle validateWorkload(const std::vector<InputEvent>& inputs) {
    ReferenceBook reference;
    OrderBook baseline;
    Oracle oracle;
    oracle.outcomes.reserve(inputs.size());
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        auto expected = applyEvent(reference, inputs[i]);
        if (applyEvent(baseline, inputs[i]) != expected)
            throw std::logic_error("baseline/reference outcome mismatch at event " + std::to_string(i));
        oracle.poolCapacity = std::max(oracle.poolCapacity, baseline.liveOrderCount());
        oracle.outcomes.push_back(std::move(expected));
    }
    oracle.state = reference.snapshot();
    oracle.traded = reference.totalTradedQuantity();
    if (baseline.snapshot() != oracle.state || baseline.totalTradedQuantity() != oracle.traded)
        throw std::logic_error("baseline/reference final state mismatch");
    return oracle;
}

void validateRun(const ExperimentRun& run, const Oracle& oracle) {
    if (run.outcomes != oracle.outcomes || run.finalState != oracle.state || run.tradedQuantity != oracle.traded ||
        run.serviced != oracle.outcomes.size())
        throw std::logic_error("invalid experiment: complete reports or final state differ from independent reference");
    for (const auto& sample : run.samples) {
        if (sample.scheduledNs > sample.startNs || sample.startNs > sample.finishNs)
            throw std::logic_error("invalid experiment timestamps");
    }
}

std::ofstream output(const std::filesystem::path& path) {
    std::ofstream file;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.open(path);
    return file;
}

void writeJson(const std::filesystem::path& path, const Json& value) {
    auto file = output(path);
    file << value.dump(2) << '\n';
    file.close();
}

Json environment() {
    Json result{{"hardware_threads", std::thread::hardware_concurrency()},
                {"build_type", QUANT_BUILD_TYPE}, {"source_sha256", QUANT_SOURCE_HASH},
                {"cpu", "unknown"}, {"ram", "unknown"}, {"virtualization", "unknown"},
                {"affinity", "not_pinned"}, {"power_policy", "not_controlled"},
                {"background_load", "not_controlled"}, {"machine_isolated", false},
                {"clock", "std::chrono::steady_clock"}, {"clock_is_steady", Clock::is_steady},
                {"clock_period_numerator", Clock::period::num}, {"clock_period_denominator", Clock::period::den},
                {"compiler_flags", "not_captured; consult CMakeCache and compile_commands.json"},
                {"readerwriterqueue_commit", queueCommit}};
#if defined(_WIN32)
    result["os"] = "Windows";
    if (const auto* cpu = std::getenv("PROCESSOR_IDENTIFIER")) result["cpu"] = cpu;
#elif defined(__linux__)
    result["os"] = "Linux";
    std::ifstream cpu("/proc/cpuinfo"), memory("/proc/meminfo");
    std::string line;
    while (std::getline(cpu, line)) {
        if (line.starts_with("model name")) { result["cpu"] = line; break; }
    }
    while (std::getline(memory, line)) {
        if (line.starts_with("MemTotal:")) { result["ram"] = line; break; }
    }
#else
    result["os"] = "other";
#endif
#if defined(__VERSION__)
    result["compiler"] = __VERSION__;
#else
    result["compiler"] = "unknown";
#endif
#if defined(NDEBUG)
    result["assertions_enabled"] = false;
#else
    result["assertions_enabled"] = true;
#endif
    return result;
}

Json resourcesJson(const PoolResources& r) {
    return {{"capacity", r.capacity}, {"live_slots", r.liveSlots}, {"peak_live_slots", r.peakLiveSlots},
            {"slot_acquisitions", r.slotAcquisitions}, {"slot_releases", r.slotReleases},
            {"pool_exhaustions", r.exhaustionRejections}, {"slot_buffer_bytes", r.slotBufferBytes},
            {"pmr_allocation_calls", r.allocationCalls}, {"pmr_deallocation_calls", r.deallocationCalls},
            {"pmr_cumulative_allocated_bytes", r.allocatedBytes}, {"pmr_live_bytes", r.liveBytes},
            {"pmr_peak_live_bytes", r.peakBytes}, {"report_buffer_allocations", r.reportBufferAllocations},
            {"report_cumulative_capacity_bytes", r.reportBufferBytes}};
}

Json saveRun(const std::filesystem::path& directory, const std::string& comparison, const std::string& variant,
             std::size_t repeat, std::size_t order, const ExperimentRun& run, const Json& env, const Json& config) {
    const auto stem = comparison + "_" + variant + "_r" + std::to_string(repeat);
    auto samples = output(directory / (stem + "_samples.csv"));
    auto trades = output(directory / (stem + "_trades.csv"));
    samples << "event_index,scheduled_ns,start_ns,finish_ns,service_ns,queue_ns,response_ns,rejected,affected,filled_quantity,resting_quantity,canceled_quantity,trade_count,backpressure_attempts\n";
    trades << "event_index,trade_index,aggressor_id,resting_id,price_ticks,quantity\n";
    std::vector<std::uint64_t> service, queue, response;
    service.reserve(run.samples.size()); queue.reserve(run.samples.size()); response.reserve(run.samples.size());
    std::size_t late = 0;
    for (std::size_t i = 0; i < run.samples.size(); ++i) {
        const auto& s = run.samples[i];
        const auto& outcome = run.outcomes[i];
        service.push_back(s.finishNs - s.startNs);
        queue.push_back(s.startNs - s.scheduledNs);
        response.push_back(s.finishNs - s.scheduledNs);
        late += s.startNs > s.scheduledNs;
        samples << i << ',' << s.scheduledNs << ',' << s.startNs << ',' << s.finishNs << ','
                << service.back() << ',' << queue.back() << ',' << response.back() << ','
                << outcome.rejected << ',' << outcome.affected << ',' << outcome.report.filledQuantity << ','
                << outcome.report.restingQuantity << ',' << outcome.report.canceledQuantity << ','
                << outcome.report.trades.size() << ',' << s.backpressureAttempts << '\n';
        for (std::size_t j = 0; j < outcome.report.trades.size(); ++j) {
            const auto& trade = outcome.report.trades[j];
            trades << i << ',' << j << ',' << trade.aggressorId << ',' << trade.restingId << ','
                   << trade.priceTicks << ',' << trade.quantity << '\n';
        }
    }
    samples.close(); trades.close();
    auto state = output(directory / (stem + "_state.csv"));
    state << "fifo_index,id,side,price_ticks,quantity,timestamp\n";
    for (std::size_t i = 0; i < run.finalState.size(); ++i) {
        const auto& value = run.finalState[i];
        state << i << ',' << value.id << ',' << static_cast<int>(value.side) << ',' << value.priceTicks << ','
              << value.quantity << ',' << value.timestamp << '\n';
    }
    state.close();
    const auto s = latencyStats(std::move(service)), q = latencyStats(std::move(queue)), r = latencyStats(std::move(response));
    Json row{{"variant", variant}, {"repeat", repeat}, {"execution_order", order}, {"events", run.samples.size()},
             {"serviced", run.serviced}, {"rejected", run.rejected}, {"unaffected", run.unaffected},
             {"dropped", 0}, {"late", late}, {"elapsed_ns", run.elapsedNs},
             {"service_p50_ns", s.p50}, {"service_p95_ns", s.p95}, {"service_p99_ns", s.p99},
             {"service_p999_ns", s.p999}, {"service_max_ns", s.maximum},
             {"queue_p50_ns", q.p50}, {"queue_p99_ns", q.p99}, {"queue_max_ns", q.maximum},
             {"response_p50_ns", r.p50}, {"response_p95_ns", r.p95}, {"response_p99_ns", r.p99},
             {"response_p999_ns", r.p999}, {"response_max_ns", r.maximum},
             {"throughput", static_cast<double>(run.serviced) * 1e9 / static_cast<double>(std::max<std::uint64_t>(1, run.elapsedNs))},
             {"throughput_unit", "events_per_second"}, {"backpressure", run.backpressureEvents},
             {"backpressure_attempts", run.backpressureAttempts}, {"max_depth", run.maxDepth},
             {"queue_storage_capacity", run.queueStorageCapacity}, {"state_equal", true},
             {"all_reports_equal", true}, {"traded_quantity", run.tradedQuantity},
             {"final_state_hash", std::to_string(hashState(run.finalState, run.tradedQuantity))},
             {"samples_file", stem + "_samples.csv"}, {"trades_file", stem + "_trades.csv"},
             {"state_file", stem + "_state.csv"}, {"manifest_file", stem + "_manifest.json"},
             {"allocations", nullptr}, {"allocation_scope", "not_instrumented"}};
    if (run.resources && run.initialResources) {
        const auto& final = *run.resources;
        const auto& initial = *run.initialResources;
        row["allocations"] = final.allocationCalls - initial.allocationCalls + final.reportBufferAllocations;
        row["allocation_scope"] = "measured operations: PMR price levels/ID nodes plus trade-vector capacity growth; excludes setup, snapshots, harness, runtime";
        row["resources_before"] = resourcesJson(initial);
        row["resources_after"] = resourcesJson(final);
    }
    writeJson(directory / (stem + "_manifest.json"),
              {{"schema_version", 1}, {"comparison", comparison}, {"boundary", boundary}, {"environment", env},
               {"config", config}, {"row", row}, {"inputs_file", "inputs.csv"},
               {"validation", "all event outcome fields and ordered final snapshot and total traded quantity equal independent ReferenceBook"}});
    return row;
}

std::string variantName(CommunicationVariant variant) {
    switch (variant) {
        case CommunicationVariant::SingleThread: return "single_thread";
        case CommunicationVariant::MutexQueue: return "bounded_mutex_queue";
        case CommunicationVariant::ReaderWriterQueue: return "moodycamel_spsc";
    }
    throw std::invalid_argument("unknown communication variant");
}

std::uint64_t writeInputs(const std::filesystem::path& directory, const std::vector<InputEvent>& inputs) {
    auto file = output(directory / "inputs.csv");
    file << "event_index,kind,id,side,price_ticks,quantity,timestamp,type,tif\n";
    std::uint64_t hash = 14695981039346656037ULL;
    const auto appendHash = [&](std::uint64_t value) {
        for (unsigned shift = 0; shift < 64; shift += 8) { hash ^= (value >> shift) & 255U; hash *= 1099511628211ULL; }
    };
    appendHash(inputs.size());
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const auto& e = inputs[i];
        file << i << ',' << static_cast<int>(e.kind) << ',' << e.order.id << ',' << static_cast<int>(e.order.side) << ','
             << e.order.priceTicks << ',' << e.order.quantity << ',' << e.order.timestamp << ','
             << static_cast<int>(e.type) << ',' << static_cast<int>(e.tif) << '\n';
        appendHash(static_cast<std::uint64_t>(e.kind)); appendHash(e.order.id);
        appendHash(static_cast<std::uint64_t>(e.order.side)); appendHash(static_cast<std::uint64_t>(e.order.priceTicks));
        appendHash(e.order.quantity); appendHash(e.order.timestamp);
        appendHash(static_cast<std::uint64_t>(e.type)); appendHash(static_cast<std::uint64_t>(e.tif));
    }
    file.close();
    return hash;
}

}  // namespace

ExperimentRun runCommunicationWorkload(const std::vector<InputEvent>& inputs, CommunicationVariant variant,
                                      CommunicationConfig config) {
    validateInputs(inputs.size(), config);
    switch (variant) {
        case CommunicationVariant::SingleThread: {
            OrderBook book;
            return directRun(book, inputs, config.arrivalIntervalNs);
        }
        case CommunicationVariant::MutexQueue: return threadedRun<MutexQueue>(inputs, config);
        case CommunicationVariant::ReaderWriterQueue: return threadedRun<SpscQueue>(inputs, config);
    }
    throw std::invalid_argument("unknown communication variant");
}

void runExperiments(std::size_t count, std::uint64_t seed, std::size_t repetitions,
                    const std::filesystem::path& directory) {
    CommunicationConfig queueConfig;
    validateInputs(count, queueConfig);
    if (repetitions < 5 || repetitions > 100) throw std::invalid_argument("experiments require 5..100 repetitions");
    if (std::filesystem::exists(directory / "experiments.json"))
        throw std::invalid_argument("output already contains experiments.json; choose a new experiment directory");
    const auto inputs = makeWorkload(count, seed, true);
    const auto oracle = validateWorkload(inputs);
    const auto warmupCount = std::min<std::size_t>(count, 2000);
    const std::vector<InputEvent> warmup(inputs.begin(), inputs.begin() + static_cast<std::ptrdiff_t>(warmupCount));
    std::filesystem::create_directories(directory);
    auto env = environment();
    env["started_unix_seconds"] = static_cast<std::int64_t>(std::time(nullptr));
    Json config{{"events", count}, {"seed", seed}, {"repetitions", repetitions},
                {"repetition_scope", "fresh books and queues in one process; not independent process runs"},
                {"workload", "synthetic_mixed_v1_with_invalid_events"}, {"warmup_events_per_variant_per_repeat", warmupCount},
                {"pool_capacity", oracle.poolCapacity}, {"pool_capacity_policy", "maximum live orders in validated baseline trace, minimum 1"},
                {"queue_capacity", queueConfig.capacity}, {"arrival_interval_ns", queueConfig.arrivalIntervalNs},
                {"arrival_model", "preloaded finite burst; all events scheduled at epoch zero"},
                {"offered_rate_events_per_second", nullptr}, {"offered_load", "finite saturated burst"},
                {"prefill_before_consumer", false}, {"quantiles", "nearest_rank"},
                {"input_hash_fnv1a64", std::to_string(writeInputs(directory, inputs))},
                {"run_order", "alternate storage; rotate and reverse communication by repeat and seed; alternate comparison order"}};
    Json storage{{"name", "storage"}, {"boundary", boundary}, {"rows", Json::array()},
                 {"controlled_change", "map/deque with level scans versus fixed order slots with linked FIFO and direct ID lookup"}};
    Json communication{{"name", "communication"}, {"boundary", boundary}, {"rows", Json::array()},
                       {"controlled_change", "same OrderBook: direct loop versus one producer/one consumer using bounded mutex or moodycamel queue"}};
    std::size_t executionOrder = 0;
    const auto storageRepeat = [&](std::size_t repeat) {
        for (std::size_t position = 0; position < 2; ++position) {
            const bool pooled = ((position + repeat + seed % 2) % 2) != 0;
            ExperimentRun run;
            if (pooled) {
                { PooledOrderBook book(oracle.poolCapacity); for (const auto& event : warmup) applyEvent(book, event); }
                PooledOrderBook book(oracle.poolCapacity);
                run = directRun(book, inputs);
            } else {
                { OrderBook book; for (const auto& event : warmup) applyEvent(book, event); }
                OrderBook book;
                run = directRun(book, inputs);
            }
            validateRun(run, oracle);
            storage["rows"].push_back(saveRun(directory, "storage", pooled ? "fixed_slot_pool" : "map_deque_baseline",
                                               repeat, executionOrder++, run, env, config));
        }
    };
    const auto communicationRepeat = [&](std::size_t repeat) {
        std::array variants{CommunicationVariant::SingleThread, CommunicationVariant::MutexQueue,
                            CommunicationVariant::ReaderWriterQueue};
        std::rotate(variants.begin(), variants.begin() + static_cast<std::ptrdiff_t>((repeat + seed % 3) % 3), variants.end());
        if (repeat % 2) std::reverse(variants.begin(), variants.end());
        for (const auto variant : variants) {
            (void)runCommunicationWorkload(warmup, variant, queueConfig);
            auto run = runCommunicationWorkload(inputs, variant, queueConfig);
            validateRun(run, oracle);
            communication["rows"].push_back(saveRun(directory, "communication", variantName(variant), repeat,
                                                     executionOrder++, run, env, config));
        }
    };
    for (std::size_t repeat = 0; repeat < repetitions; ++repeat) {
        if ((repeat + seed % 2) % 2) { communicationRepeat(repeat); storageRepeat(repeat); }
        else { storageRepeat(repeat); communicationRepeat(repeat); }
    }
    Json report{{"schema_version", 1}, {"mode", "measured"}, {"environment", env}, {"config", config},
                {"comparisons", Json::array({storage, communication})},
                {"notes", Json::array({
                    "All complete event reports, ordered final snapshots and traded quantities were compared with the independent ReferenceBook before publishing this report; hashes are only audit identifiers.",
                    "Setup, warmup, oracle validation, snapshots, file I/O, thread creation and join are outside measured service; worker wakeup after the common epoch is inside response and throughput.",
                    "Every event has the same precomputed schedule across variants. The default is a finite saturated burst, not a measured steady offered rate. Producer retries never reset scheduled time.",
                    "Rejected includes invalid input; serviced includes rejected and unaffected requests. Queue retries are backpressure, not rejection or drops.",
                    "Queue payloads are indices into the same immutable precomputed workload. Both threaded variants reserve at most queue_capacity admissions and yield on retry; producer and consumer are not pinned.",
                    "max_depth is the exact maximum observed admission occupancy, including reserved-but-unpublished and dequeued-but-not-yet-released slots; it is not an instantaneous library queue-size measurement.",
                    "SPSC uses only preallocated readerwriterqueue try_enqueue/try_dequeue. Physical storage can exceed the logical admission cap; queue_storage_capacity reports the library capacity. Library metadata and thread stacks are not measured.",
                    "Pool allocations count only PMR level/index operations plus report-vector growth during measured operations. Fixed buffers allocate during setup. Baseline allocations are unknown; null does not mean zero. Snapshot, harness, runtime and total process allocations are not counted.",
                    "The pool is bounded in live order slots; map/index/report allocations remain. Full execution reports are planned before mutation, which adds traversal and lookup work and may cost more than the baseline.",
                    "Repeats use fresh state in one process and are not independent process replicates. Use run_experiments.py for independent child processes; compare run-level dispersion rather than pooling correlated event samples.",
                    "Shared-machine synthetic measurements are exploratory. Clock calls, atomic admission/depth counters, outcome retention and scheduler behavior contribute observer overhead. No network, exchange, strategy or tick-to-order latency is measured.",
                    "No speedup is assumed. Uncontrolled affinity, power, virtualization and background work can dominate tails. Nanosecond units do not imply nanosecond clock accuracy; small samples cannot establish p99.9 stability."
                })}};
    writeJson(directory / "experiments.json", report);
    std::cout << "Validated " << repetitions << " repetitions of storage and communication; results: "
              << (directory / "experiments.json").string() << '\n';
}

}  // namespace quant
