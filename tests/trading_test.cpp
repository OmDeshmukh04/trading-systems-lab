#include "TradingEngine.hpp"
#include "Persistence.hpp"
#include <gtest/gtest.h>
#include <fstream>
#include <chrono>

namespace {
struct RunDirectory {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("quant-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    RunDirectory() { std::filesystem::create_directories(path); }
    ~RunDirectory() { std::error_code error; std::filesystem::remove_all(path,error); }
};
}
using namespace quant;

TEST(TradingConfig, RejectsInvalidTypesAndBounds) {
    EXPECT_THROW(TradingConfig::fromJson({{"seed",-1}}),std::invalid_argument);
    EXPECT_THROW(TradingConfig::fromJson({{"seed",1.5}}),std::invalid_argument);
    EXPECT_THROW(TradingConfig::fromJson({{"rounds",1}}),std::invalid_argument);
    EXPECT_THROW(TradingConfig::fromJson({{"fault","random"}}),std::invalid_argument);
    EXPECT_THROW(TradingConfig::fromJson({{"unknown",1}}),std::invalid_argument);
    EXPECT_THROW(TradingConfig::fromJson({{"max_position",1},{"quote_quantity",2}}),std::invalid_argument);
}
TEST(Trading, DelayedMarketAndFillDeliveryAndRecovery) {
    TradingEngine engine;
    engine.run();
    const auto result = engine.report("test");
    EXPECT_EQ(result["summary"]["outstanding"],0);
    EXPECT_GT(result["summary"]["fills"].get<int>(),0);
    EXPECT_GT(result["summary"]["recoveries"].get<int>(),0);
    bool unknown = false, gap = false, execution = false;
    for (const auto& row : result["events"]) {
        if (row["kind"] == "session_start") { EXPECT_TRUE(row["market"]["bids"].empty()); }
        if (row["kind"] == "disconnect") {
            for (const auto& order : row["orders"]) if (order["state"] == "Unknown") unknown = true;
        }
        if (row["detail"].get<std::string>().find("sequence gap") != std::string::npos) gap = true;
        if (row["kind"] == "execution_report") execution = true;
        EXPECT_LE(row["position"].get<int>()+row["reserved_buys"].get<int>(),20);
        EXPECT_GE(row["position"].get<int>()-row["reserved_sells"].get<int>(),-20);
    }
    EXPECT_TRUE(unknown);
    EXPECT_TRUE(gap);
    EXPECT_TRUE(execution);
}
TEST(TradingConfig, StrategyAndDrawdownBounds) {
    for (const auto& value : {Json{{"strategy","unknown"}}, Json{{"half_spread_ticks",0}},
        Json{{"half_spread_ticks",11}}, Json{{"drawdown_limit_ticks",-1}},
        Json{{"drawdown_limit_ticks",1000001}}, Json{{"drawdown_limit_ticks",true}}}) {
        EXPECT_THROW(TradingConfig::fromJson(value),std::invalid_argument);
    }
    EXPECT_EQ(TradingConfig::fromJson(Json::object()).json(),TradingConfig{}.json());
}
TEST(Trading, MicropriceUsesDeliveredTopLevelQuantity) {
    TradingEngine original;
    original.step();
    auto state = original.snapshot();
    state["config"]["strategy"] = "microprice";
    auto& delivered = state["pending"][0]["data"]["orders"];
    for (auto& order : delivered) if (order["id"] == 1) order["quantity"] = 300;
    auto engine = TradingEngine::restore(state);
    engine.step();
    const auto intent = engine.nextEvent();
    EXPECT_EQ(intent["kind"],"order_intent");
    EXPECT_EQ(intent["data"]["price_ticks"],10002);
    EXPECT_EQ(intent["data"]["side"],"buy");
}
TEST(Trading, StrategiesPreserveReservationsAndDeterministicRestart) {
    for (const auto policy : {"midpoint","inventory_skew","microprice"}) {
        TradingConfig config;
        config.strategy = policy;
        config.rounds = 8;
        config.halfSpread = 2;
        config.drawdownLimit = 20;
        TradingEngine full(config),partial(config);
        full.run();
        for (int i=0;i<20 && partial.pending();++i) partial.step();
        auto restored = TradingEngine::restore(partial.snapshot());
        restored.run();
        EXPECT_EQ(full.snapshot(),restored.snapshot());
        EXPECT_EQ(full.report("test")["summary"]["outstanding"],0);
    }
}
TEST(Trading, DrawdownLatchBlocksNewApprovalsAndSurvivesRecovery) {
    TradingConfig config;
    config.drawdownLimit = 1;
    TradingEngine engine(config);
    bool triggered = false;
    while (engine.pending()) {
        engine.step();
        const auto& row = engine.audit().back();
        if (triggered && row["kind"] == "order_intent") { EXPECT_NE(row["detail"],"approved"); }
        if (engine.snapshot()["drawdown_control"]["triggered"] == true) {
            triggered = true;
            auto restored = TradingEngine::restore(engine.snapshot());
            EXPECT_EQ(restored.snapshot(),engine.snapshot());
        }
    }
    EXPECT_TRUE(triggered);
    EXPECT_EQ(engine.report("test")["summary"]["outstanding"],0);
    EXPECT_TRUE(engine.report("test")["summary"]["drawdown_triggered"].get<bool>());
}
TEST(Trading, SnapshotPreservesPendingEventsAndFullReplay) {
    TradingConfig config;
    config.rounds = 4;
    TradingEngine full(config);
    full.run();
    for (const std::size_t checkpoint : {1U,5U,12U,30U,50U}) {
        TradingEngine before(config);
        for (std::size_t i=0;i<checkpoint && before.pending();++i) before.step();
        auto resumed = TradingEngine::restore(Json::parse(before.snapshot().dump()));
        EXPECT_EQ(before.snapshot(),resumed.snapshot());
        resumed.run();
        EXPECT_EQ(resumed.snapshot(),full.snapshot());
    }
}
TEST(Trading, ZeroAndAsymmetricLatenciesRemainDeterministic) {
    for (const auto fault : {"none","all","gap","disconnect","duplicate"}) {
        TradingConfig config;
        config.rounds = 3;
        config.fault = fault;
        config.orderLatency = 0;
        config.feedLatency = 0;
        config.reportLatency = 0;
        TradingEngine first(config),second(config);
        first.run(); second.run();
        EXPECT_EQ(first.snapshot(),second.snapshot());
        EXPECT_EQ(first.report("test")["summary"]["outstanding"],0);
        config.reportLatency = 1000000;
        config.feedLatency = 100;
        TradingEngine delayed(config);
        EXPECT_NO_THROW(delayed.run());
        EXPECT_EQ(delayed.report("test")["summary"]["outstanding"],0);
    }
}
TEST(Trading, RecordedEventMutationIsRejectedBeforeDispatch) {
    TradingEngine engine;
    auto next = engine.nextEvent();
    next["kind"] = "disconnect";
    const auto before = engine.snapshot();
    EXPECT_THROW(engine.step(&next),std::invalid_argument);
    EXPECT_EQ(engine.snapshot(),before);
}
TEST(Trading, ParameterMatrixKeepsLedgerAndShutdownConsistent) {
    for (std::uint64_t seed = 0; seed < 16; ++seed) {
        SCOPED_TRACE(seed);
        TradingConfig config;
        config.seed = seed;
        config.rounds = 4;
        config.maxPosition = 1+static_cast<std::int64_t>(seed%8);
        config.quoteQuantity = static_cast<std::uint32_t>(config.maxPosition);
        config.orderLatency = seed%3 == 0 ? 1000000 : 0;
        config.feedLatency = seed%3 == 1 ? 1000000 : 0;
        config.reportLatency = seed%3 == 2 ? 1000000 : 0;
        TradingEngine engine(config);
        EXPECT_NO_THROW(engine.run());
        EXPECT_EQ(engine.report("test")["summary"]["outstanding"],0);
    }
}
TEST(Persistence, CheckpointSuffixMatchesUninterruptedRun) {
    RunDirectory directory;
    TradingConfig config; config.rounds = 3;
    const auto result = simulateTrading(config,directory.path,12);
    EXPECT_EQ(result["summary"]["recovery_verified"],true);
    EXPECT_EQ(result["summary"]["trace_verified"],true);
    const auto recovered = recoverTrading(directory.path);
    EXPECT_EQ(recovered["verified"],true);
    EXPECT_EQ(recovered["snapshot_event"],12);
}
TEST(Persistence, TornTailIsRejectedOrExplicitlySalvaged) {
    RunDirectory directory;
    {
        JournalWriter writer(directory.path/"journal.jsonl");
        writer.append({{"event","first"}});
        writer.append({{"event","second"}});
    }
    const auto path = directory.path/"journal.jsonl";
    std::filesystem::resize_file(path,std::filesystem::file_size(path)-8);
    EXPECT_THROW(readJournal(path),std::invalid_argument);
    const auto salvaged = readJournal(path,true);
    EXPECT_TRUE(salvaged.truncatedTail);
    ASSERT_EQ(salvaged.records.size(),1U);
    EXPECT_EQ(salvaged.records[0].payload["event"],"first");
}
TEST(Persistence, RestartWithoutFinalStateResumesCommittedJournal) {
    RunDirectory directory;
    TradingConfig config; config.rounds = 3;
    EXPECT_EQ(simulateTrading(config,directory.path,4,7)["stopped"],true);
    EXPECT_FALSE(std::filesystem::exists(directory.path/"final.json"));
    const auto result = recoverTrading(directory.path);
    EXPECT_TRUE(result["verified"].get<bool>());
    EXPECT_GT(result["resumed_events"].get<int>(),0);
    EXPECT_TRUE(std::filesystem::exists(directory.path/"run.json"));
    EXPECT_TRUE(recoverTrading(directory.path)["verified"].get<bool>());
}
TEST(Persistence, CommittedCorruptionIsNotSilentlySkipped) {
    RunDirectory directory;
    const auto path = directory.path/"journal.jsonl";
    { JournalWriter writer(path); writer.append({{"event","first"}}); }
    std::fstream file(path,std::ios::binary|std::ios::in|std::ios::out);
    std::string line; std::getline(file,line);
    const auto location = line.find("first");
    ASSERT_NE(location,std::string::npos);
    file.seekp(static_cast<std::streamoff>(location)); file.put('z'); file.close();
    EXPECT_THROW(readJournal(path,true),std::invalid_argument);
}
TEST(Persistence, CheckedSnapshotRejectsMutationAndWrongVersion) {
    RunDirectory directory;
    const auto path = directory.path/"snapshot.json";
    writeCheckedState(path,{{"schema_version",1},{"value",10}});
    EXPECT_EQ(readCheckedState(path)["value"],10);
    auto changed = readJson(path); changed["value"] = 11;
    writeJsonAtomic(path,changed);
    EXPECT_THROW(readCheckedState(path),std::invalid_argument);
    writeCheckedState(path,{{"schema_version",2},{"value",10}});
    EXPECT_THROW(readCheckedState(path),std::invalid_argument);
}
TEST(Risk, SnapshotRoundtripKeepsDedupAndCancelReservations) {
    RiskGateway original;
    original.setMarketHealthy(true);
    ASSERT_EQ(original.reserve({1,Side::Buy,100,5,0}),RiskDecision::Approved);
    original.applyFill({1,1,100,2});
    original.requestCancel(1);
    RiskGateway restored;
    restored.restore(Json::parse(original.snapshot().dump()));
    EXPECT_EQ(original.snapshot(),restored.snapshot());
    EXPECT_FALSE(restored.applyFill({1,1,100,2}));
    EXPECT_EQ(restored.reservedBuys(),3);
}
