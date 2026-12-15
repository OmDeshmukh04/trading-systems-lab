#include "Benchmark.hpp"
#include "ReferenceBook.hpp"
#include "Statistics.hpp"
#include "Workload.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <thread>

namespace quant {
namespace {
using Clock = std::chrono::steady_clock;
struct Sample { std::uint64_t scheduled{}, start{}, finish{}; };
struct Run {
    std::vector<Sample> samples;
    std::vector<EventOutcome> outcomes;
    std::vector<Order> book;
    std::uint64_t traded{}, elapsed{};
};
template<class Book>
Run measure(const std::vector<InputEvent>& inputs, std::uint64_t interval) {
    {
        Book warmup;
        for (std::size_t i = 0; i < std::min<std::size_t>(inputs.size(), 2000); ++i) applyEvent(warmup, inputs[i]);
    }
    Book book;
    Run run;
    run.samples.resize(inputs.size());
    run.outcomes.resize(inputs.size());
    const auto epoch = Clock::now();
    const auto elapsed = [&] {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - epoch).count());
    };
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const auto scheduled = static_cast<std::uint64_t>(i) * interval;
        while (elapsed() < scheduled) { }
        const auto start = elapsed();
        run.outcomes[i] = applyEvent(book, inputs[i]);
        const auto finish = elapsed();
        run.samples[i] = {scheduled, start, finish};
    }
    run.elapsed = elapsed();
    run.book = book.snapshot();
    run.traded = book.totalTradedQuantity();
    return run;
}

std::ofstream output(const std::filesystem::path& path) {
    std::ofstream file;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.open(path);
    return file;
}
}

void runBenchmark(std::size_t count, std::uint64_t seed, std::uint64_t interval,
                  const std::filesystem::path& directory) {
    if (!count || count > 2'000'000 || interval > 1'000'000 ||
        (count > 1 && interval > 30'000'000'000ULL / (count - 1)))
        throw std::invalid_argument("benchmark requires 1..2000000 events and a schedule of at most 30 seconds");
    const auto inputs = makeWorkload(count, seed);
    Run baseline, reference;
    // Alternate run order by seed. These first measurements are exploratory, not a controlled research result.
    if (seed % 2) { reference = measure<ReferenceBook>(inputs, interval); baseline = measure<OrderBook>(inputs, interval); }
    else { baseline = measure<OrderBook>(inputs, interval); reference = measure<ReferenceBook>(inputs, interval); }
    if (baseline.outcomes != reference.outcomes || baseline.book != reference.book || baseline.traded != reference.traded)
        throw std::logic_error("benchmark invalid: candidate and reference disagree");
    std::filesystem::create_directories(directory);
    auto summary = output(directory / "summary.csv");
    summary << "engine,events,elapsed_ns,events_per_second,service_p50_ns,service_p95_ns,service_p99_ns,service_p999_ns,service_max_ns,response_p50_ns,response_p95_ns,response_p99_ns,response_p999_ns,response_max_ns,rejected,unaffected\n";
    const auto save = [&](const char* name, const Run& run) {
        auto samples = output(directory / (std::string(name) + "_samples.csv"));
        samples << "event_index,scheduled_ns,start_ns,finish_ns,service_ns,queue_ns,response_ns,rejected,affected\n";
        std::vector<std::uint64_t> service, response;
        service.reserve(count); response.reserve(count);
        std::size_t rejected = 0, unaffected = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& s = run.samples[i];
            service.push_back(s.finish - s.start); response.push_back(s.finish - s.scheduled);
            rejected += run.outcomes[i].rejected;
            unaffected += !run.outcomes[i].affected;
            samples << i << ',' << s.scheduled << ',' << s.start << ',' << s.finish << ','
                    << s.finish - s.start << ',' << s.start - s.scheduled << ',' << s.finish - s.scheduled << ','
                    << run.outcomes[i].rejected << ',' << run.outcomes[i].affected << '\n';
        }
        samples.close();
        const auto a = latencyStats(std::move(service)), b = latencyStats(std::move(response));
        const auto throughput = static_cast<double>(count) * 1e9 / static_cast<double>(std::max<std::uint64_t>(1, run.elapsed));
        summary << name << ',' << count << ',' << run.elapsed << ',' << throughput << ','
                << a.p50 << ',' << a.p95 << ',' << a.p99 << ',' << a.p999 << ',' << a.maximum << ','
                << b.p50 << ',' << b.p95 << ',' << b.p99 << ',' << b.p999 << ',' << b.maximum << ','
                << rejected << ',' << unaffected << '\n';
        std::cout << name << ": service p50=" << a.p50 << "ns p99=" << a.p99 << "ns; events/s=" << throughput << '\n';
    };
    save("map_deque_baseline", baseline);
    save("scan_reference", reference);
    summary.close();
    auto workload = output(directory / "inputs.csv");
    workload << "event_index,kind,id,side,price_ticks,quantity,timestamp,type,tif\n";
    for (std::size_t i = 0; i < count; ++i) {
        const auto& e = inputs[i];
        workload << i << ',' << static_cast<int>(e.kind) << ',' << e.order.id << ',' << static_cast<int>(e.order.side) << ','
                 << e.order.priceTicks << ',' << e.order.quantity << ',' << e.order.timestamp << ','
                 << static_cast<int>(e.type) << ',' << static_cast<int>(e.tif) << '\n';
    }
    workload.close();
    auto manifest = output(directory / "manifest.txt");
    manifest << "schema_version=1\nworkload=synthetic_mixed_v1\nseed=" << seed << "\nevents=" << count
             << "\narrival_interval_ns=" << interval << "\narrival_model=preloaded_fixed_schedule_unbounded_backlog\n"
             << "boundary=in_process_matching_including_validation_and_result_materialization\n"
             << "response_includes=harness_bookkeeping_and_queueing\nclock=std_chrono_steady_clock\n"
             << "warmup_events=" << std::min<std::size_t>(count, 2000)
             << "\nfirst_engine=" << (seed % 2 ? "scan_reference" : "map_deque_baseline")
             << "\nquantiles=nearest_rank\nstate_and_all_reports_equal=true\nbook_hash=" << hashState(baseline.book, baseline.traded)
             << "\nhardware_threads=" << std::thread::hardware_concurrency()
             << "\nbuild_type=" << QUANT_BUILD_TYPE << "\nsource_sha256=" << QUANT_SOURCE_HASH
             << "\naffinity=not_pinned\npower_policy=not_controlled\nbackground_load=not_controlled\n";
#if defined(_WIN32)
    manifest << "os=Windows\n";
    if (const auto cpu = std::getenv("PROCESSOR_IDENTIFIER")) manifest << "cpu=" << cpu << '\n';
#elif defined(__linux__)
    manifest << "os=Linux\n";
#else
    manifest << "os=other\n";
#endif
#if defined(__VERSION__)
    manifest << "compiler=" << __VERSION__ << '\n';
#elif defined(_MSC_VER)
    manifest << "compiler_msvc=" << _MSC_VER << '\n';
#endif
    manifest << "limitations=no_network_no_tick_to_order_no_allocations_counted_no_controlled_repetitions\n";
    manifest.close();
    std::cout << "All event outcomes and final state agree. Raw results: " << directory.string() << '\n';
}
}
