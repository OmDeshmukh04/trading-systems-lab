#include "Benchmark.hpp"
#include "Simulation.hpp"
#include "TradingEngine.hpp"
#include "Persistence.hpp"
#include "Itch.hpp"
#include "Experiments.hpp"
#include "FeedStudy.hpp"
#include <charconv>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string_view>

namespace {
std::uint64_t number(std::string_view value) {
    std::uint64_t result{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    if (error != std::errc{} || end != value.data() + value.size()) throw std::invalid_argument("expected an unsigned integer");
    return result;
}
void help() {
    std::cout << "C++20 Trading Systems Laboratory\n"
        << "  trading_lab simulate [--config config.json] [--out reports/simulation] [--stop-after 0]\n"
        << "  trading_lab recover --input RUN_DIRECTORY\n"
        << "  trading_lab protocol-demo [--out reports/protocol]\n"
        << "  trading_lab protocol --input file.itch [--out reports/protocol]\n"
        << "  trading_lab experiment [--events 20000] [--seed 42] [--repetitions 5] [--out reports/experiment]\n"
        << "  trading_lab feed-study [--events 20000] [--seed 42] [--out reports/feed-study]\n"
        << "  trading_lab demo [--seed 42] [--out reports/demo]\n"
        << "  trading_lab benchmark [--events 20000] [--seed 42] [--interval-ns 1000] [--out reports/benchmark]\n"
        << "Demo uses synthetic data and virtual time. Benchmark measures in-process matching.\n"
        << "feed-study measures a synthetic MoldUDP64/ITCH replay through quote and risk decisions; it excludes networking.\n"
        << "An interval of zero submits one preloaded burst. Use a fresh --out directory for each run.\n"
        << "simulate and experiment reject existing run files; demo/benchmark/protocol may replace their outputs.\n";
}
}
int main(int argc, char** argv) {
    try {
        if (argc < 2 || std::string_view(argv[1]) == "--help") { help(); return 0; }
        const std::string command = argv[1];
        const std::set<std::string> commands{"demo","benchmark","simulate","recover","protocol-demo","protocol","experiment","feed-study"};
        if (!commands.contains(command)) throw std::invalid_argument("unknown command");
        std::uint64_t seed = 42, events = 20000, interval = 1000, repetitions = 5, stopAfter = 0;
        std::filesystem::path input, config;
        std::filesystem::path directory = std::filesystem::path("reports") / command;
        std::set<std::string> seen;
        for (int i = 2; i < argc; i += 2) {
            const std::string flag = argv[i];
            if (i + 1 >= argc || !seen.insert(flag).second) throw std::invalid_argument("missing value or repeated option");
            const std::string value = argv[i + 1];
            if (flag == "--seed" && (command == "demo" || command == "benchmark" || command == "experiment" || command == "feed-study")) seed = number(value);
            else if (flag == "--out" && !value.empty()) directory = value;
            else if (flag == "--events" && (command == "benchmark" || command == "experiment" || command == "feed-study")) events = number(value);
            else if (flag == "--interval-ns" && command == "benchmark") interval = number(value);
            else if (flag == "--repetitions" && command == "experiment") repetitions = number(value);
            else if (flag == "--config" && command == "simulate") config = value;
            else if (flag == "--stop-after" && command == "simulate") stopAfter = number(value);
            else if (flag == "--input" && (command == "recover" || command == "protocol")) input = value;
            else throw std::invalid_argument("unsupported option: " + flag);
        }
        if (command == "demo") {
            const auto result = quant::runDemo(seed);
            if (result != quant::runDemo(seed)) throw std::logic_error("deterministic rerun diverged");
            quant::writeDemo(result, seed, directory);
            std::cout << "Synthetic scenario complete; deterministic rerun matched all audit rows and final state.\n"
                      << "audit_events=" << result.audit.size() << " position=" << result.position
                      << " cash_ticks=" << result.cashTicks << " reservations=" << result.remainingReservations << '\n'
                      << "Audit trace: " << (directory / "audit.csv").string() << '\n';
        } else if (command == "benchmark") {
            if (events == 0 || events > 2'000'000) throw std::invalid_argument("events must be between 1 and 2000000");
            quant::runBenchmark(static_cast<std::size_t>(events), seed, interval, directory);
        } else if (command == "simulate") {
            const auto settings = config.empty() ? quant::TradingConfig{} : quant::TradingConfig::fromJson(quant::readJson(config));
            if (stopAfter > 20000) throw std::invalid_argument("stop-after exceeds event limit");
            const auto run = quant::simulateTrading(settings,directory,40,static_cast<std::size_t>(stopAfter));
            std::cout << (run.contains("summary") ? run.at("summary") : run).dump(2) << '\n';
        } else if (command == "recover") {
            if (input.empty()) throw std::invalid_argument("--input is required");
            std::cout << quant::recoverTrading(input).dump(2) << '\n';
        } else if (command == "protocol" || command == "protocol-demo") {
            std::filesystem::create_directories(directory);
            if (command == "protocol-demo") { input = directory/"fixture.itch"; quant::writeItchDemo(input); }
            if (input.empty()) throw std::invalid_argument("--input is required");
            const auto result = quant::replayItchFile(input);
            quant::writeJsonAtomic(directory/"protocol.json",result);
            std::cout << result.at("summary").dump(2) << '\n';
        } else if (command == "experiment") {
            if (events == 0 || events > 2000000 || repetitions < 5 || repetitions > 100)
                throw std::invalid_argument("experiment needs 1..2000000 events and 5..100 repetitions");
            quant::runExperiments(static_cast<std::size_t>(events),seed,static_cast<std::size_t>(repetitions),directory);
        } else if (command == "feed-study") {
            if (events == 0 || events > 1000000)
                throw std::invalid_argument("feed-study events must be between 1 and 1000000");
            quant::runFeedStudy(static_cast<std::size_t>(events), seed, directory);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
