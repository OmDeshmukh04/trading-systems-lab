#include "TradingEngine.hpp"
#include "QuotePolicy.hpp"
#include "StateCodec.hpp"
#include "Persistence.hpp"
#include <algorithm>
#include <numeric>
#include <random>
#include <set>

namespace quant {
TradingConfig TradingConfig::fromJson(const Json& value) {
    if (!value.is_object()) throw std::invalid_argument("configuration must be an object");
    const std::set<std::string> allowed{"seed","rounds","order_latency_ns","feed_latency_ns","report_latency_ns",
                                        "fault","max_position","quote_quantity","strategy","half_spread_ticks","drawdown_limit_ticks"};
    for (const auto& [key, field] : value.items()) {
        (void)field;
        if (!allowed.contains(key)) throw std::invalid_argument("unknown simulation option: " + key);
    }
    TradingConfig config;
    auto merged = config.json();
    merged.update(value);
    config.seed = unsignedField(merged,"seed",UINT32_MAX);
    config.rounds = static_cast<std::uint32_t>(unsignedField(merged,"rounds",100));
    config.orderLatency = unsignedField(merged,"order_latency_ns",1000000);
    config.feedLatency = unsignedField(merged,"feed_latency_ns",1000000);
    config.reportLatency = unsignedField(merged,"report_latency_ns",1000000);
    config.maxPosition = signedField(merged,"max_position");
    config.quoteQuantity = static_cast<std::uint32_t>(unsignedField(merged,"quote_quantity",100));
    config.fault = merged.at("fault").get<std::string>();
    config.strategy = merged.value("strategy",std::string{"inventory_skew"});
    config.halfSpread = merged.contains("half_spread_ticks") ? static_cast<std::uint32_t>(unsignedField(merged,"half_spread_ticks",10)) : 3;
    config.drawdownLimit = merged.contains("drawdown_limit_ticks") ? signedField(merged,"drawdown_limit_ticks") : 0;
    if ((config.strategy != "inventory_skew" && config.strategy != "midpoint" && config.strategy != "microprice") ||
        !config.halfSpread || config.drawdownLimit < 0 || config.drawdownLimit > 1000000)
        throw std::invalid_argument("invalid strategy or drawdown configuration");
    if (config.rounds < 2 || config.maxPosition < 1 || config.maxPosition > 1000 ||
        config.quoteQuantity < 1 || config.quoteQuantity > config.maxPosition ||
        (config.fault != "all" && config.fault != "none" && config.fault != "gap" &&
         config.fault != "disconnect" && config.fault != "duplicate")) throw std::invalid_argument("invalid simulation configuration");
    return config;
}
Json TradingConfig::json() const {
    Json result{{"seed",seed},{"rounds",rounds},{"order_latency_ns",orderLatency},{"feed_latency_ns",feedLatency},
            {"report_latency_ns",reportLatency},{"fault",fault},{"max_position",maxPosition},{"quote_quantity",quoteQuantity}};
    // Omitted defaults preserve replay equality for version-1 saved runs.
    if (strategy != "inventory_skew") result["strategy"] = strategy;
    if (halfSpread != 3) result["half_spread_ticks"] = halfSpread;
    if (drawdownLimit) result["drawdown_limit_ticks"] = drawdownLimit;
    return result;
}

TradingEngine::TradingEngine(TradingConfig config) : TradingEngine(std::move(config),true) {}
TradingEngine::TradingEngine(TradingConfig config, bool initialize)
    : config_(TradingConfig::fromJson(config.json())), risk_({100,config_.maxPosition,100000000}) {
    roundDuration_ = std::max<std::uint64_t>(50000,8 * (config_.orderLatency + config_.feedLatency + config_.reportLatency + 1));
    if (!initialize) return;
    for (std::uint64_t i = 0; i < 5; ++i) {
        venue_.submit({1+i,Side::Buy,9990-static_cast<std::int64_t>(i)*5,100,0});
        venue_.submit({6+i,Side::Sell,10010+static_cast<std::int64_t>(i)*5,100,0});
    }
    schedule(0,"session_start");
    std::mt19937_64 rng(config_.seed);
    for (std::uint64_t round = 1; round <= config_.rounds; ++round) {
        const auto time = round * roundDuration_;
        schedule(time,"external_order",{{"side",rng()%2 == 0 ? "buy" : "sell"},
                                         {"quantity",1+rng()%12},{"round",round}});
        schedule(time+roundDuration_/3,"quote_timer");
    }
    if (enabled("gap")) schedule(roundDuration_*2-roundDuration_/4,"arm_feed_gap");
    if (enabled("disconnect")) {
        const auto time = roundDuration_ * std::max<std::uint32_t>(1,config_.rounds/2) + roundDuration_/4;
        schedule(time,"disconnect");
        schedule(time+roundDuration_+config_.reportLatency,"reconnect");
    }
    schedule((static_cast<std::uint64_t>(config_.rounds)+2)*roundDuration_,"kill_switch");
}
bool TradingEngine::enabled(const std::string& fault) const { return config_.fault == fault || config_.fault == "all"; }
void TradingEngine::schedule(std::uint64_t time, std::string kind, Json data) {
    if (time < now_ || time > 100000000000ULL || events_.size() > 100000 || serial_ == UINT64_MAX)
        throw std::invalid_argument("invalid event schedule");
    Event event{time,++serial_,cause_,std::move(kind),std::move(data)};
    events_.emplace(std::pair{time,event.serial},std::move(event));
}
Json TradingEngine::eventJson(const Event& event) {
    return {{"time_ns",event.time},{"serial",event.serial},{"cause_seq",event.cause},{"kind",event.kind},{"data",event.data}};
}
Json TradingEngine::nextEvent() const {
    if (events_.empty()) throw std::logic_error("no pending event");
    return eventJson(events_.begin()->second);
}
void TradingEngine::step(const Json* expected) {
    if (events_.empty()) throw std::logic_error("no event to dispatch");
    const auto event = events_.begin()->second;
    if (expected && eventJson(event) != *expected) throw std::invalid_argument("recorded event diverges from scheduled event");
    events_.erase(events_.begin());
    now_ = event.time;
    cause_ = audit_.size()+1;
    detail_.clear();
    dispatch(event);
    checkDrawdown();
    assertState();
    record(event);
}
void TradingEngine::run() {
    while (pending()) {
        if (audit_.size() >= 20000) throw std::runtime_error("simulation event safety limit reached");
        step();
    }
}

Json TradingEngine::depth(const std::vector<Order>& orders) {
    std::map<std::int64_t,std::uint64_t,std::greater<>> bids;
    std::map<std::int64_t,std::uint64_t> asks;
    for (const auto& order : orders) {
        if (order.side == Side::Buy) bids[order.priceTicks] += order.quantity;
        else asks[order.priceTicks] += order.quantity;
    }
    Json result{{"bids",Json::array()},{"asks",Json::array()}};
    for (const auto& [price,quantity] : bids) result["bids"].push_back({{"price_ticks",price},{"quantity",quantity}});
    for (const auto& [price,quantity] : asks) result["asks"].push_back({{"price_ticks",price},{"quantity",quantity}});
    return result;
}
std::int64_t TradingEngine::mid() const {
    std::optional<std::int64_t> bid, ask;
    for (const auto& order : market_) {
        if (order.side == Side::Buy) bid = std::max(bid.value_or(order.priceTicks),order.priceTicks);
        else ask = std::min(ask.value_or(order.priceTicks),order.priceTicks);
    }
    if (!bid || !ask || *bid >= *ask) return 0;
    return std::midpoint(*bid,*ask);
}

void TradingEngine::emitMarket(bool allowDrop) {
    Json data{{"sequence",++feedSequence_},{"exchange_time",now_},{"orders",encodeOrders(venue_.snapshot())}};
    if (allowDrop && dropNext_ && !dropped_) {
        dropNext_ = false;
        dropped_ = true;
        detail_ += " dropped_feed_sequence=" + std::to_string(feedSequence_);
        return;
    }
    schedule(now_+config_.feedLatency,"feed_receive",data);
    if (enabled("duplicate") && feedSequence_ % 11 == 0)
        schedule(now_+config_.feedLatency+1,"feed_receive",std::move(data));
}

void TradingEngine::accountVenue(const ExecutionReport& report) {
    for (const auto& trade : report.trades) {
        for (const auto id : {trade.aggressorId,trade.restingId}) {
            if (!orders_.contains(id)) continue;
            Fill fill{++nextExecution_,id,trade.priceTicks,trade.quantity};
            executions_.emplace(fill.executionId,fill);
            const auto data = encodeFill(fill);
            schedule(now_+config_.reportLatency,"execution_report",data);
            if (enabled("duplicate") && !duplicatedFill_) {
                duplicatedFill_ = true;
                schedule(now_+config_.reportLatency+std::max<std::uint64_t>(1,config_.reportLatency/2),"execution_report",data);
            }
        }
    }
}
bool TradingEngine::applyExecution(const Fill& fill) {
    if (!risk_.applyFill(fill)) { ++duplicates_; return false; }
    auto& order = orders_.at(fill.orderId);
    if (fill.quantity > order.leaves) throw std::logic_error("OMS overfill");
    order.filled += fill.quantity;
    order.leaves -= fill.quantity;
    if (!order.leaves) { order.state = "Filled"; order.cancelPending = false; }
    else if (order.state != "Unknown") order.state = order.cancelPending ? "PendingCancel" : "PartiallyFilled";
    return true;
}

void TradingEngine::quote() {
    if (killed_) return;
    if (!connected_ || health_ != "live" || !mid()) { ++blocked_; return; }
    if (now_-marketReceiveTime_ > 3*roundDuration_) {
        health_ = "stale";
        risk_.setMarketHealthy(false);
        ++blocked_;
        cancelAll();
        requestRecovery();
        return;
    }
    if (!risk_.outstanding().empty()) return;
    const auto midpoint = mid();
    TopOfBookInputs top{};
    if (config_.strategy == "microprice") {
        const auto book = depth(market_);
        const auto& bid = book.at("bids").at(0);
        const auto& ask = book.at("asks").at(0);
        top = {bid.at("price_ticks").get<std::int64_t>(), ask.at("price_ticks").get<std::int64_t>(),
               bid.at("quantity").get<std::uint64_t>(), ask.at("quantity").get<std::uint64_t>()};
    } else {
        // Only the midpoint is used by the other policies; equal-size synthetic
        // levels preserve that midpoint without adding a second book traversal.
        top = {midpoint, midpoint + 1, 1, 1};
    }
    const auto decision = computeQuotePolicy(config_.strategy, top, risk_.position(),
        config_.halfSpread, config_.quoteQuantity, nextOrder_, now_);
    if (!decision) { ++blocked_; return; }
    nextOrder_ += 2;
    schedule(now_,"order_intent",encodeOrder(decision->bid));
    schedule(now_,"order_intent",encodeOrder(decision->ask));
}
void TradingEngine::cancelAll() {
    for (const auto& outstanding : risk_.outstanding()) {
        auto& managed = orders_.at(outstanding.id);
        if (!managed.cancelPending && connected_) {
            managed.cancelPending = true;
            schedule(now_,"cancel_intent",{{"order_id",outstanding.id}});
        }
    }
}
void TradingEngine::requestRecovery() {
    if (!connected_ || recoveryPending_) return;
    recoveryPending_ = true;
    health_ = "recovering";
    schedule(now_+config_.orderLatency+1,"snapshot_request");
}
void TradingEngine::applyMarket(const Json& data, bool recovery) {
    const auto sequence = unsignedField(data,"sequence");
    highestFeed_ = std::max(highestFeed_,sequence);
    if (!connected_) { detail_ = "feed unavailable during disconnect"; return; }
    if (recovery) {
        recoveryPending_ = false;
        if (sequence < highestFeed_) { detail_ = "snapshot behind observed suffix; retry"; requestRecovery(); return; }
    } else {
        if (sequence < expectedFeed_) { ++duplicates_; detail_ = "duplicate feed ignored"; return; }
        if (health_ != "live" && health_ != "synchronizing") { detail_ = "feed gated pending recovery"; return; }
        if (sequence != expectedFeed_) {
            health_ = "stale";
            risk_.setMarketHealthy(false);
            ++blocked_;
            detail_ = "sequence gap expected="+std::to_string(expectedFeed_)+" received="+std::to_string(sequence);
            cancelAll();
            requestRecovery();
            return;
        }
    }
    auto orders = decodeOrders(data.at("orders"));
    OrderBook checked;
    checked.restore(orders,0);
    market_ = std::move(orders);
    expectedFeed_ = sequence+1;
    marketReceiveTime_ = now_;
    health_ = "live";
    risk_.setMarketHealthy(true);
    if (recovery) { ++recoveryCount_; detail_ = "snapshot and contiguous feed boundary installed"; }
    quote();
}

void TradingEngine::dispatch(const Event& event) {
    const auto& data = event.data;
    if (event.kind == "session_start") {
        detail_ = "synthetic single-instrument session; tick=0.01; fees=0";
        emitMarket();
    } else if (event.kind == "feed_receive") {
        applyMarket(data,false);
    } else if (event.kind == "order_intent") {
        auto order = decodeOrder(data);
        auto decision = risk_.reserve(order);
        if (decision == RiskDecision::Approved && (!mid() || std::abs(order.priceTicks-mid()) > 15)) {
            risk_.acknowledgeCancel(order.id);
            decision = RiskDecision::InvalidOrder;
            detail_ = "price collar rejected";
        } else detail_ = toString(decision);
        ManagedOrder managed{order,0,order.quantity,"PendingNew",false,false,event.cause};
        if (decision != RiskDecision::Approved) {
            managed.state = "Rejected";
            managed.leaves = 0;
            ++rejected_;
        } else schedule(now_+config_.orderLatency,"venue_new",data);
        if (!orders_.emplace(order.id,std::move(managed)).second) throw std::logic_error("client ID reused");
    } else if (event.kind == "venue_new") {
        const auto order = decodeOrder(data);
        accountVenue(venue_.submit(order));
        schedule(now_+config_.reportLatency,"new_ack",{{"order_id",order.id}});
        emitMarket();
    } else if (event.kind == "new_ack") {
        auto& order = orders_.at(unsignedField(data,"order_id"));
        if (!connected_) { order.state = "Unknown"; detail_ = "ack lost; reservation retained"; return; }
        order.acknowledged = true;
        if (order.leaves && order.state != "Canceled" && order.state != "Rejected")
            order.state = order.cancelPending ? "PendingCancel" : (order.filled ? "PartiallyFilled" : "Live");
        if (killed_) cancelAll();
    } else if (event.kind == "execution_report") {
        const auto fill = decodeFill(data);
        if (!connected_) { detail_ = "execution delivery lost; venue ledger retained for reconciliation"; return; }
        detail_ = applyExecution(fill) ? "execution applied id="+std::to_string(fill.executionId) : "duplicate execution ignored";
    } else if (event.kind == "external_order") {
        const auto side = data.at("side") == "buy" ? Side::Buy : Side::Sell;
        const auto quantity = static_cast<std::uint32_t>(unsignedField(data,"quantity",100));
        accountVenue(venue_.submit({nextExternal_++,side,0,quantity,now_},OrderType::Market));
        detail_ = std::string(side == Side::Buy ? "buy " : "sell ")+std::to_string(quantity);
        emitMarket(true);
    } else if (event.kind == "quote_timer") {
        cancelAll();
        quote();
    } else if (event.kind == "cancel_intent") {
        const auto id = unsignedField(data,"order_id");
        auto& order = orders_.at(id);
        if (!risk_.hasOrder(id)) { order.cancelPending = false; detail_ = "already terminal"; return; }
        risk_.requestCancel(id);
        if (!connected_) { order.state = "Unknown"; detail_ = "cancel unsent; reservation retained"; return; }
        order.state = "PendingCancel";
        schedule(now_+config_.orderLatency,"venue_cancel",data);
    } else if (event.kind == "venue_cancel") {
        const auto id = unsignedField(data,"order_id");
        const bool removed = venue_.cancel(id);
        schedule(now_+config_.reportLatency,"cancel_ack",{{"order_id",id},{"removed",removed}});
        emitMarket();
    } else if (event.kind == "cancel_ack") {
        const auto id = unsignedField(data,"order_id");
        auto& order = orders_.at(id);
        if (!connected_) { if (order.leaves) order.state = "Unknown"; detail_ = "cancel ack lost; exposure retained"; return; }
        risk_.acknowledgeCancel(id);
        order.cancelPending = false;
        if (order.leaves) { order.leaves = 0; order.state = "Canceled"; }
        quote();
    } else if (event.kind == "arm_feed_gap") {
        dropNext_ = true;
        detail_ = "next external market update will be dropped";
    } else if (event.kind == "snapshot_request") {
        if (!connected_) { recoveryPending_ = false; return; }
        schedule(now_+config_.feedLatency,"snapshot_receive",{{"sequence",feedSequence_},
            {"exchange_time",now_},{"orders",encodeOrders(venue_.snapshot())}});
    } else if (event.kind == "snapshot_receive") {
        applyMarket(data,true);
    } else if (event.kind == "disconnect") {
        connected_ = false;
        health_ = "stale";
        risk_.setMarketHealthy(false);
        recoveryPending_ = false;
        for (auto& [id,order] : orders_) if (risk_.hasOrder(id)) order.state = "Unknown";
        detail_ = "transport unavailable; all unresolved reservations retained";
    } else if (event.kind == "reconnect") {
        connected_ = true;
        health_ = "recovering";
        recoveryPending_ = true;
        schedule(now_+config_.orderLatency,"reconcile_request");
    } else if (event.kind == "reconcile_request") {
        Json fills = Json::array();
        for (const auto& [id,fill] : executions_) fills.push_back(encodeFill(fill));
        schedule(now_+config_.reportLatency,"reconcile_receive",{{"fills",fills},{"orders",encodeOrders(venue_.snapshot())},
                 {"sequence",feedSequence_},{"exchange_time",now_}});
    } else if (event.kind == "reconcile_receive") {
        for (const auto& fill : data.at("fills")) applyExecution(decodeFill(fill));
        const auto venueOrders = decodeOrders(data.at("orders"));
        for (auto& [id,order] : orders_) {
            if (!risk_.hasOrder(id)) continue;
            const auto found = std::find_if(venueOrders.begin(),venueOrders.end(),[id](const auto& o) { return o.id == id; });
            if (found == venueOrders.end()) {
                risk_.acknowledgeCancel(id);
                order.leaves = 0;
                order.state = "Canceled";
            } else {
                if (found->quantity != order.leaves) throw std::logic_error("reconciliation leaves disagree");
                order.state = order.filled ? "PartiallyFilled" : "Live";
                order.acknowledged = true;
            }
            order.cancelPending = false;
        }
        applyMarket(data,true);
        cancelAll();
        detail_ += "; execution ledger reconciled; unknown exposure resolved";
    } else if (event.kind == "kill_switch") {
        killed_ = true;
        risk_.setKillSwitch(true);
        cancelAll();
        detail_ = "latched; cancel acknowledgements still required";
    } else throw std::invalid_argument("unknown scheduled event: "+event.kind);
}

Json TradingEngine::ordersJson() const {
    Json result = Json::array();
    for (const auto& [id,order] : orders_) {
        auto value = encodeOrder(order.original);
        value.update({{"filled",order.filled},{"leaves",order.leaves},{"state",order.state},
                      {"cancel_pending",order.cancelPending},{"acknowledged",order.acknowledged},{"cause_seq",order.cause}});
        result.push_back(std::move(value));
    }
    return result;
}
void TradingEngine::record(const Event& event) {
    std::uint64_t orderId = 0;
    if (event.data.contains("order_id")) orderId = unsignedField(event.data,"order_id");
    else if (event.data.contains("id")) orderId = unsignedField(event.data,"id");
    const auto value = mid();
    audit_.push_back({{"seq",audit_.size()+1},{"time_ns",now_},{"kind",event.kind},{"order_id",orderId},
        {"cause_seq",event.cause},{"detail",detail_},{"health",health_},{"connected",connected_},
        {"position",risk_.position()},{"cash_ticks",risk_.cashTicks()},
        {"pnl_ticks",risk_.cashTicks()+risk_.position()*value},{"mark_price_ticks",value},
        {"reserved_buys",risk_.reservedBuys()},{"reserved_sells",risk_.reservedSells()},
        {"market",depth(market_)},{"venue",depth(venue_.snapshot())},{"orders",ordersJson()}});
}
void TradingEngine::assertState() const {
    if (auto error = venue_.invariantViolation()) throw std::logic_error(*error);
    if (risk_.position()+risk_.reservedBuys() > config_.maxPosition ||
        risk_.position()-risk_.reservedSells() < -config_.maxPosition) throw std::logic_error("exposure invariant violated");
    for (const auto& outstanding : risk_.outstanding()) {
        const auto& order = orders_.at(outstanding.id);
        if (outstanding.quantity != order.leaves || order.filled+order.leaves != order.original.quantity)
            throw std::logic_error("OMS reservation mismatch");
    }
}

void TradingEngine::checkDrawdown() {
    if (!config_.drawdownLimit || (!mid() && risk_.position())) return;
    const auto equity = risk_.cashTicks()+risk_.position()*mid();
    peakEquity_ = std::max(peakEquity_,equity);
    if (!killed_ && peakEquity_-equity >= config_.drawdownLimit) {
        drawdownTriggered_ = true;
        killed_ = true;
        risk_.setKillSwitch(true);
        cancelAll();
        detail_ += "; drawdown limit latched; pending exposure retained until acknowledgement";
    }
}

Json TradingEngine::snapshot() const {
    Json pending = Json::array(), executions = Json::array();
    for (const auto& [key,event] : events_) pending.push_back(eventJson(event));
    for (const auto& [id,fill] : executions_) executions.push_back(encodeFill(fill));
    Json result{{"schema_version",1},{"config",config_.json()},{"venue",encodeOrders(venue_.snapshot())},
        {"traded_quantity",venue_.totalTradedQuantity()},{"risk",risk_.snapshot()},{"orders",ordersJson()},
        {"executions",executions},{"market",encodeOrders(market_)},{"pending",pending},{"audit",audit_},
        {"now",now_},{"serial",serial_},{"cause",cause_},{"next_order",nextOrder_},{"next_external",nextExternal_},
        {"next_execution",nextExecution_},{"feed_sequence",feedSequence_},{"expected_feed",expectedFeed_},
        {"highest_feed",highestFeed_},{"market_receive_time",marketReceiveTime_},{"duplicates",duplicates_},
        {"blocked",blocked_},{"rejected",rejected_},{"recovery_count",recoveryCount_},{"health",health_},
        {"connected",connected_},{"killed",killed_},{"drop_next",dropNext_},{"dropped",dropped_},
        {"duplicated_fill",duplicatedFill_},{"recovery_pending",recoveryPending_}};
    if (config_.drawdownLimit) result["drawdown_control"] = {{"peak_equity_ticks",peakEquity_},{"triggered",drawdownTriggered_}};
    return result;
}

TradingEngine TradingEngine::restore(const Json& state) {
    if (state.at("schema_version") != 1) throw std::invalid_argument("unsupported engine schema");
    TradingEngine engine(TradingConfig::fromJson(state.at("config")),false);
    engine.venue_.restore(decodeOrders(state.at("venue")),unsignedField(state,"traded_quantity"));
    engine.risk_.restore(state.at("risk"));
    const std::set<std::string> states{"PendingNew","Live","PartiallyFilled","PendingCancel","Filled","Canceled","Rejected","Unknown"};
    for (const auto& value : state.at("orders")) {
        ManagedOrder order{decodeOrder(value),static_cast<std::uint32_t>(unsignedField(value,"filled",UINT32_MAX)),
            static_cast<std::uint32_t>(unsignedField(value,"leaves",UINT32_MAX)),value.at("state").get<std::string>(),
            value.at("cancel_pending").get<bool>(),value.at("acknowledged").get<bool>(),unsignedField(value,"cause_seq")};
        if (!states.contains(order.state) || static_cast<std::uint64_t>(order.filled)+order.leaves > order.original.quantity ||
            !engine.orders_.emplace(order.original.id,order).second) throw std::invalid_argument("invalid OMS snapshot");
    }
    for (const auto& value : state.at("executions")) {
        const auto fill = decodeFill(value);
        if (!engine.orders_.contains(fill.orderId) || !engine.executions_.emplace(fill.executionId,fill).second)
            throw std::invalid_argument("invalid venue execution ledger");
    }
    engine.market_ = decodeOrders(state.at("market"));
    OrderBook checkedMarket;
    checkedMarket.restore(engine.market_,0);
    engine.now_ = unsignedField(state,"now",100000000000ULL);
    engine.serial_ = unsignedField(state,"serial",1000000);
    engine.cause_ = unsignedField(state,"cause",20000);
    engine.nextOrder_ = unsignedField(state,"next_order",1000000);
    engine.nextExternal_ = unsignedField(state,"next_external",2000000);
    engine.nextExecution_ = unsignedField(state,"next_execution",1000000);
    engine.feedSequence_ = unsignedField(state,"feed_sequence",1000000);
    engine.expectedFeed_ = unsignedField(state,"expected_feed",1000001);
    engine.highestFeed_ = unsignedField(state,"highest_feed",1000000);
    engine.marketReceiveTime_ = unsignedField(state,"market_receive_time",engine.now_);
    engine.duplicates_ = unsignedField(state,"duplicates",1000000);
    engine.blocked_ = unsignedField(state,"blocked",1000000);
    engine.rejected_ = unsignedField(state,"rejected",1000000);
    engine.recoveryCount_ = unsignedField(state,"recovery_count",1000000);
    engine.health_ = state.at("health").get<std::string>();
    if (engine.health_ != "live" && engine.health_ != "stale" && engine.health_ != "recovering" && engine.health_ != "synchronizing")
        throw std::invalid_argument("invalid market health");
    engine.connected_ = state.at("connected").get<bool>();
    engine.killed_ = state.at("killed").get<bool>();
    if (engine.config_.drawdownLimit) {
        engine.peakEquity_ = signedField(state.at("drawdown_control"),"peak_equity_ticks");
        engine.drawdownTriggered_ = state.at("drawdown_control").at("triggered").get<bool>();
        if (engine.peakEquity_ < 0 || (engine.drawdownTriggered_ && !engine.killed_))
            throw std::invalid_argument("invalid drawdown control state");
    }
    engine.dropNext_ = state.at("drop_next").get<bool>();
    engine.dropped_ = state.at("dropped").get<bool>();
    engine.duplicatedFill_ = state.at("duplicated_fill").get<bool>();
    engine.recoveryPending_ = state.at("recovery_pending").get<bool>();
    engine.audit_ = state.at("audit");
    if (!engine.audit_.is_array() || engine.audit_.size() > 20000) throw std::invalid_argument("invalid audit array");
    std::set<std::uint64_t> serials;
    for (const auto& value : state.at("pending")) {
        Event event{unsignedField(value,"time_ns",100000000000ULL),unsignedField(value,"serial",engine.serial_),
            unsignedField(value,"cause_seq",20000),value.at("kind").get<std::string>(),value.at("data")};
        if (event.time < engine.now_ || !event.serial || !serials.insert(event.serial).second)
            throw std::invalid_argument("invalid pending event");
        engine.events_.emplace(std::pair{event.time,event.serial},std::move(event));
    }
    engine.assertState();
    return engine;
}

Json TradingEngine::report(const std::string& runId) const {
    const auto snapshotRisk = risk_.snapshot();
    return {{"schema_version",1},{"run_id",runId},{"mode","simulation"},{"config",config_.json()},
        {"price_scale",100},{"events",audit_},
        {"summary",{{"event_count",audit_.size()},{"position",risk_.position()},{"cash_ticks",risk_.cashTicks()},
            {"pnl_ticks",risk_.cashTicks()+risk_.position()*mid()},{"fills",snapshotRisk.at("fills").size()},
            {"rejected",rejected_},{"blocked",blocked_},{"duplicates",duplicates_},{"recoveries",recoveryCount_},
            {"outstanding",risk_.outstanding().size()},{"drawdown_triggered",drawdownTriggered_},
            {"recovery_verified",false},{"trace_verified",false}}},
        {"verification",{{"durability","journal committed before event application"},{"checksum","FNV-1a 64; corruption detection, not authentication"},
            {"scope","local simulated venue; no network; no live profit claims"}}}};
}

Json simulateTrading(const TradingConfig& config, const std::filesystem::path& directory, std::size_t checkpointAfter, std::size_t stopAfter) {
    if (!checkpointAfter) throw std::invalid_argument("checkpoint event must be positive");
    if (std::filesystem::exists(directory/"initial.json")) throw std::invalid_argument("simulation directory already contains a run");
    std::filesystem::create_directories(directory);
    TradingEngine engine(config);
    const auto initial = engine.snapshot();
    const auto identity = checksum(initial.dump());
    writeCheckedState(directory/"initial.json",{{"schema_version",1},{"run_identity",identity},{"engine",initial}});
    bool checkpointWritten = false;
    {
        JournalWriter journal(directory/"journal.jsonl");
        while (engine.pending()) {
            if (journal.count() >= 20000) throw std::runtime_error("event limit reached");
            const auto event = engine.nextEvent();
            journal.append({{"run_identity",identity},{"event",event}});
            engine.step(&event);
            if (journal.count() == checkpointAfter) {
                writeCheckedState(directory/"checkpoint.json",{{"schema_version",1},{"run_identity",identity},
                    {"input_offset",journal.count()},{"journal_checksum",journal.digest()},{"engine",engine.snapshot()}});
                checkpointWritten = true;
            }
            if (stopAfter && journal.count() == stopAfter) {
                if (!checkpointWritten) writeCheckedState(directory/"checkpoint.json",{{"schema_version",1},{"run_identity",identity},
                    {"input_offset",journal.count()},{"journal_checksum",journal.digest()},{"engine",engine.snapshot()}});
                Json stopped{{"stopped",true},{"events",journal.count()},{"pending",engine.pending()},
                             {"detail","Committed event boundary; use recover --input to resume in a new process"}};
                writeJsonAtomic(directory/"stopped.json",stopped);
                return stopped;
            }
        }
        if (!checkpointWritten) writeCheckedState(directory/"checkpoint.json",{{"schema_version",1},{"run_identity",identity},
            {"input_offset",journal.count()},{"journal_checksum",journal.digest()},{"engine",engine.snapshot()}});
    }
    writeCheckedState(directory/"final.json",{{"schema_version",1},{"run_identity",identity},{"engine",engine.snapshot()}});
    auto rerun = TradingEngine::restore(initial);
    rerun.run();
    if (rerun.snapshot() != engine.snapshot()) throw std::logic_error("full deterministic replay disagrees");
    const auto recovery = recoverTrading(directory);
    auto result = engine.report(directory.filename().string());
    result["summary"]["trace_verified"] = true;
    result["summary"]["recovery_verified"] = recovery.at("verified");
    result["verification"]["checkpoint_event"] = recovery.at("snapshot_event");
    result["verification"]["full_state_equal"] = true;
    writeJsonAtomic(directory/"run.json",result);
    writeJsonAtomic(directory/"verification.json",result.at("verification"));
    return result;
}

Json recoverTrading(const std::filesystem::path& directory, bool allowTruncatedTail) {
    const auto initial = readCheckedState(directory/"initial.json");
    const auto checkpoint = readCheckedState(directory/"checkpoint.json");
    const bool hasFinal = std::filesystem::exists(directory/"final.json");
    const auto final = hasFinal ? readCheckedState(directory/"final.json") : Json();
    const auto journal = readJournal(directory/"journal.jsonl",allowTruncatedTail);
    const auto identity = initial.at("run_identity");
    if (identity != checksum(initial.at("engine").dump()) || checkpoint.at("run_identity") != identity ||
        (hasFinal && final.at("run_identity") != identity))
        throw std::invalid_argument("run identity mismatch");
    const auto offset = unsignedField(checkpoint,"input_offset",journal.records.size());
    const auto prefixDigest = offset ? journal.records.at(static_cast<std::size_t>(offset-1)).digest : "0000000000000000";
    if (checkpoint.at("journal_checksum") != prefixDigest) throw std::invalid_argument("checkpoint journal boundary mismatch");
    for (const auto& row : journal.records) if (row.payload.at("run_identity") != identity)
        throw std::invalid_argument("journal belongs to another run");
    auto engine = TradingEngine::restore(checkpoint.at("engine"));
    for (std::size_t i = static_cast<std::size_t>(offset); i < journal.records.size(); ++i)
        engine.step(&journal.records[i].payload.at("event"));
    const auto recorded = engine.audit().size();
    if (!hasFinal && journal.truncatedTail) throw std::invalid_argument("truncate torn tail explicitly before durable continuation");
    if (!hasFinal) {
        JournalWriter writer(directory/"journal.jsonl",true);
        while (engine.pending()) {
            if (writer.count() >= 20000) throw std::runtime_error("event limit reached");
            const auto event = engine.nextEvent();
            writer.append({{"run_identity",identity},{"event",event}});
            engine.step(&event);
        }
    } else engine.run();
    auto reference = TradingEngine::restore(initial.at("engine"));
    reference.run();
    const bool verified = engine.snapshot() == reference.snapshot() && (!hasFinal || engine.snapshot() == final.at("engine"));
    if (!verified) throw std::logic_error("recovered full state disagrees with uninterrupted run");
    Json result{{"verified",true},{"events",engine.audit().size()},{"snapshot_event",offset},
                {"recorded_events",journal.records.size()},{"resumed_events",engine.audit().size()-recorded},
                {"truncated_tail",journal.truncatedTail},
                {"detail","Complete book, OMS, exposure, execution ledger, pending events and audit agree"}};
    writeJsonAtomic(directory/"recovery.json",result);
    if (!hasFinal) {
        writeCheckedState(directory/"final.json",{{"schema_version",1},{"run_identity",identity},{"engine",engine.snapshot()}});
        auto report = engine.report(directory.filename().string());
        report["summary"]["recovery_verified"] = true;
        report["summary"]["trace_verified"] = true;
        report["verification"]["checkpoint_event"] = offset;
        report["verification"]["full_state_equal"] = true;
        writeJsonAtomic(directory/"run.json",report);
        writeJsonAtomic(directory/"verification.json",report.at("verification"));
    }
    return result;
}
}
