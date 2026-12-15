#include "Itch.hpp"

#include <algorithm>
#include <fstream>
#include <limits>
#include <utility>

namespace quant::itch {
namespace {

[[noreturn]] void fail(ErrorCode code, const std::string& message) {
    throw ProtocolError(code, message);
}

std::uint64_t be(Bytes bytes, std::size_t offset, std::size_t length) {
    if (offset > bytes.size() || length > bytes.size() - offset)
        fail(ErrorCode::Truncated, "truncated integer field");
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < length; ++i) value = (value << 8U) | bytes[offset + i];
    return value;
}

std::string ascii(Bytes bytes, std::size_t offset, std::size_t length, bool trim = false) {
    std::string value;
    for (std::size_t i = offset; i < offset + length; ++i) {
        if (bytes[i] < 32 || bytes[i] > 126) fail(ErrorCode::InvalidField, "non-ASCII alpha field");
        value.push_back(static_cast<char>(bytes[i]));
    }
    if (trim) {
        const auto end = value.find_last_not_of(' ');
        value.resize(end == std::string::npos ? 0 : end + 1);
    }
    return value;
}

void choice(char value, std::string_view allowed, const char* field) {
    if (allowed.find(value) == std::string_view::npos)
        fail(ErrorCode::InvalidField, std::string("invalid ") + field);
}

void validate(const Message& m) {
    if (!payloadLength(m.type)) fail(ErrorCode::UnsupportedType, "unsupported ITCH message type");
    if (m.timeNs >= 86400000000000ULL) fail(ErrorCode::InvalidField, "timestamp outside trading day");
    if ((m.type == 'S') != (m.stockLocate == 0))
        fail(ErrorCode::InvalidField, "invalid stock locate for message type");
    if (m.type == 'S') choice(m.eventCode, "OSQMEC", "system event");
    if (m.type == 'H') choice(m.tradingState, "HPQT", "trading state");
    if (m.type == 'A' || m.type == 'F') choice(m.side, "BS", "order side");
    if (m.type == 'C') choice(m.printable, "YN", "printable flag");
    if (m.type == 'R' || m.type == 'H' || m.type == 'A' || m.type == 'F') {
        if (m.stock.empty() || m.stock.size() > 8 || m.stock.find(' ') != std::string::npos)
            fail(ErrorCode::InvalidField, "invalid stock symbol");
    }
    if (m.type == 'A' || m.type == 'F' || m.type == 'U' || m.type == 'C') {
        if (m.priceTicks > 2000000000U) fail(ErrorCode::InvalidField, "price exceeds ITCH Price(4) maximum");
    }
    if (m.type == 'A' || m.type == 'F' || m.type == 'U' || m.type == 'C' ||
        m.type == 'E' || m.type == 'X') {
        if (m.quantity == 0) fail(ErrorCode::InvalidField, "zero share quantity");
    }
}

void writeInteger(std::span<std::uint8_t> out, std::size_t offset, std::size_t length,
                  std::uint64_t value) {
    for (std::size_t i = length; i > 0; --i) {
        out[offset + i - 1] = static_cast<std::uint8_t>(value & 255U);
        value >>= 8U;
    }
}

} // namespace

ProtocolError::ProtocolError(ErrorCode code, const std::string& message)
    : std::runtime_error(message), code_(code) {}

ReconstructionBook::ReconstructionBook(const ReconstructionBook& other)
    : orders_(other.orders_),
      usedOrderIds_(std::make_shared<std::set<std::uint64_t>>(*other.usedOrderIds_)),
      instruments_(other.instruments_), executedQuantity_(other.executedQuantity_),
      messageCount_(other.messageCount_), started_(other.started_), ended_(other.ended_),
      marketOpen_(other.marketOpen_) {}

ReconstructionBook& ReconstructionBook::operator=(const ReconstructionBook& other) {
    if (this == &other) return *this;
    ReconstructionBook copy(other);
    *this = std::move(copy);
    return *this;
}

ReconstructionBook ReconstructionBook::transactionalClone() const {
    ReconstructionBook candidate;
    candidate.orders_ = orders_;
    candidate.usedOrderIds_ = usedOrderIds_;
    candidate.instruments_ = instruments_;
    candidate.executedQuantity_ = executedQuantity_;
    candidate.messageCount_ = messageCount_;
    candidate.started_ = started_;
    candidate.ended_ = ended_;
    candidate.marketOpen_ = marketOpen_;
    candidate.stageOrderIds_ = true;
    return candidate;
}

void ReconstructionBook::commitStagedOrderIds() {
    usedOrderIds_->merge(stagedOrderIds_);
    stagedOrderIds_.clear();
    stageOrderIds_ = false;
}

bool ReconstructionBook::hasUsedOrderId(std::uint64_t id) const {
    return usedOrderIds_->contains(id) || stagedOrderIds_.contains(id);
}

std::optional<std::size_t> payloadLength(char type) noexcept {
    switch (type) {
    case 'S': return 12;
    case 'R': return 39;
    case 'A': return 36;
    case 'F': return 40;
    case 'E': return 31;
    case 'C': return 36;
    case 'X': return 23;
    case 'D': return 19;
    case 'U': return 35;
    case 'H': return 25;
    default: return std::nullopt;
    }
}

Message decodePayload(Bytes p) {
    if (p.empty()) fail(ErrorCode::Truncated, "empty ITCH payload");
    Message m;
    m.type = static_cast<char>(p[0]);
    const auto length = payloadLength(m.type);
    if (!length) fail(ErrorCode::UnsupportedType, "unsupported ITCH type byte " + std::to_string(p[0]));
    if (p.size() != *length) fail(ErrorCode::WrongLength, "incorrect length for ITCH type " + std::string(1, m.type));
    m.stockLocate = static_cast<std::uint16_t>(be(p, 1, 2));
    m.trackingNumber = static_cast<std::uint16_t>(be(p, 3, 2));
    m.timeNs = be(p, 5, 6);
    const auto u32 = [&](std::size_t offset) { return static_cast<std::uint32_t>(be(p, offset, 4)); };
    const auto alpha = [&](std::size_t offset) { return ascii(p, offset, 1)[0]; };
    switch (m.type) {
    case 'S': m.eventCode = alpha(11); break;
    case 'R': {
        m.stock = ascii(p, 11, 8, true);
        auto& d = m.directory;
        d.marketCategory = alpha(19);
        d.financialStatus = alpha(20);
        d.roundLotSize = u32(21);
        d.roundLotsOnly = alpha(25);
        d.issueClassification = alpha(26);
        d.issueSubtype = ascii(p, 27, 2);
        d.authenticity = alpha(29);
        d.shortSaleThreshold = alpha(30);
        d.ipoFlag = alpha(31);
        d.luldTier = alpha(32);
        d.etpFlag = alpha(33);
        d.etpLeverageFactor = u32(34);
        d.inverse = alpha(38);
        break;
    }
    case 'H':
        m.stock = ascii(p, 11, 8, true);
        m.tradingState = alpha(19);
        (void)alpha(20); // Reserved alpha byte, no semantics assigned.
        m.reason = ascii(p, 21, 4);
        break;
    case 'A': case 'F':
        m.orderId = be(p, 11, 8);
        m.side = alpha(19);
        m.quantity = u32(20);
        m.stock = ascii(p, 24, 8, true);
        m.priceTicks = u32(32);
        if (m.type == 'F') m.attribution = ascii(p, 36, 4, true);
        break;
    case 'E': case 'C':
        m.orderId = be(p, 11, 8);
        m.quantity = u32(19);
        m.matchNumber = be(p, 23, 8);
        m.printable = m.type == 'C' ? alpha(31) : 'Y';
        if (m.type == 'C') m.priceTicks = u32(32);
        break;
    case 'X':
        m.orderId = be(p, 11, 8);
        m.quantity = u32(19);
        break;
    case 'D': m.orderId = be(p, 11, 8); break;
    case 'U':
        m.orderId = be(p, 11, 8);
        m.newOrderId = be(p, 19, 8);
        m.quantity = u32(27);
        m.priceTicks = u32(31);
        break;
    default: fail(ErrorCode::UnsupportedType, "unsupported ITCH type");
    }
    validate(m);
    return m;
}

void ReconstructionBook::reset() { *this = ReconstructionBook{}; }

std::optional<Execution> ReconstructionBook::apply(const Message& m) {
    validate(m);
    if (ended_) fail(ErrorCode::Session, "ITCH message after end of messages");
    if (messageCount_ == std::numeric_limits<std::uint64_t>::max())
        fail(ErrorCode::Limit, "message counter overflow");
    if (m.type == 'S') {
        if ((m.eventCode == 'O') == started_)
            fail(ErrorCode::Session, "session requires one initial S/O message");
        if (m.eventCode == 'O') started_ = true;
        if (m.eventCode == 'Q') marketOpen_ = true;
        if (m.eventCode == 'M' || m.eventCode == 'E' || m.eventCode == 'C') marketOpen_ = false;
        if (m.eventCode == 'C') ended_ = true;
        ++messageCount_;
        return std::nullopt;
    }
    if (!started_) fail(ErrorCode::Session, "ITCH session has not started");
    if (m.type == 'R') {
        if (instruments_.contains(m.stockLocate)) fail(ErrorCode::UnknownLocate, "directory locate already assigned");
        for (const auto& [locate, instrument] : instruments_) {
            (void)locate;
            if (instrument.stock == m.stock) fail(ErrorCode::SymbolMismatch, "stock already assigned another locate");
        }
        instruments_.emplace(m.stockLocate, Instrument{m.stock, m.directory, 'H', {}});
        ++messageCount_;
        return std::nullopt;
    }
    const auto instrument = instruments_.find(m.stockLocate);
    if (instrument == instruments_.end()) fail(ErrorCode::UnknownLocate, "unknown stock locate");
    if (m.type == 'H' || m.type == 'A' || m.type == 'F') {
        if (instrument->second.stock != m.stock) fail(ErrorCode::SymbolMismatch, "stock does not match directory locate");
    }
    if (m.type == 'H') {
        instrument->second.reason = m.reason;
        instrument->second.tradingState = m.tradingState;
        ++messageCount_;
        return std::nullopt;
    }
    if (m.type == 'A' || m.type == 'F') {
        if (hasUsedOrderId(m.orderId)) fail(ErrorCode::DuplicateOrder, "order reference reused within session");
        orders_.emplace(m.orderId, ReconstructedOrder{
            Order{m.orderId, m.side == 'B' ? Side::Buy : Side::Sell, m.priceTicks, m.quantity, m.timeNs},
            m.stockLocate, m.attribution});
        if (stageOrderIds_) stagedOrderIds_.insert(m.orderId);
        else usedOrderIds_->insert(m.orderId);
        ++messageCount_;
        return std::nullopt;
    }
    const auto found = orders_.find(m.orderId);
    if (found == orders_.end()) fail(ErrorCode::UnknownOrder, "unknown order reference");
    if (found->second.stockLocate != m.stockLocate) fail(ErrorCode::SymbolMismatch, "order belongs to another locate");
    auto& order = found->second.order;
    std::optional<Execution> execution;
    if (m.type == 'U') {
        if (hasUsedOrderId(m.newOrderId)) fail(ErrorCode::DuplicateOrder, "replacement reference already used");
        auto replacement = found->second;
        replacement.order = Order{m.newOrderId, order.side, m.priceTicks, m.quantity, m.timeNs};
        orders_.emplace(m.newOrderId, std::move(replacement));
        if (stageOrderIds_) stagedOrderIds_.insert(m.newOrderId);
        else usedOrderIds_->insert(m.newOrderId);
        orders_.erase(found);
    } else if (m.type == 'D') {
        orders_.erase(found);
    } else {
        if (m.quantity > order.quantity) fail(ErrorCode::ExcessQuantity, "reduction exceeds displayed quantity");
        if (m.type == 'E' || m.type == 'C') {
            if (m.quantity > std::numeric_limits<std::uint64_t>::max() - executedQuantity_)
                fail(ErrorCode::Limit, "execution counter overflow");
            execution = Execution{m.orderId, m.matchNumber, m.timeNs, m.stockLocate, m.quantity,
                m.type == 'C' ? m.priceTicks : static_cast<std::uint32_t>(order.priceTicks), m.printable == 'Y'};
            executedQuantity_ += m.quantity;
        }
        order.quantity -= m.quantity;
        if (order.quantity == 0) orders_.erase(found);
    }
    ++messageCount_;
    return execution;
}

std::optional<ReconstructedOrder> ReconstructionBook::find(std::uint64_t id) const {
    const auto it = orders_.find(id);
    return it == orders_.end() ? std::nullopt : std::optional{it->second};
}

std::vector<ReconstructedOrder> ReconstructionBook::snapshot() const {
    std::vector<ReconstructedOrder> result;
    result.reserve(orders_.size());
    for (const auto& [id, order] : orders_) { (void)id; result.push_back(order); }
    return result;
}

std::vector<Level> ReconstructionBook::levels(std::uint16_t locate, Side side) const {
    std::map<std::int64_t, Level> aggregated;
    for (const auto& [id, entry] : orders_) {
        (void)id;
        if (entry.stockLocate != locate || entry.order.side != side) continue;
        auto& level = aggregated[entry.order.priceTicks];
        if (entry.order.quantity > std::numeric_limits<std::uint64_t>::max() - level.quantity)
            fail(ErrorCode::Limit, "level quantity overflow");
        level.priceTicks = entry.order.priceTicks;
        level.quantity += entry.order.quantity;
        ++level.orderCount;
    }
    std::vector<Level> result;
    for (const auto& [price, level] : aggregated) { (void)price; result.push_back(level); }
    if (side == Side::Buy) std::reverse(result.begin(), result.end());
    return result;
}

std::vector<Level> ReconstructionBook::bidLevels(std::uint16_t locate) const { return levels(locate, Side::Buy); }
std::vector<Level> ReconstructionBook::askLevels(std::uint16_t locate) const { return levels(locate, Side::Sell); }

bool ReconstructionBook::tradingAllowed(std::uint16_t locate) const noexcept {
    const auto it = instruments_.find(locate);
    return started_ && !ended_ && marketOpen_ && it != instruments_.end() && it->second.tradingState == 'T';
}

MoldPacket decodeMoldPacket(Bytes p, std::size_t maxDatagramBytes) {
    if (p.size() > maxDatagramBytes) fail(ErrorCode::Limit, "MoldUDP64 datagram exceeds bound");
    if (p.size() < 20) fail(ErrorCode::Truncated, "truncated MoldUDP64 header");
    MoldPacket packet;
    packet.session.assign(reinterpret_cast<const char*>(p.data()), 10);
    packet.sequence = be(p, 10, 8);
    const auto count = be(p, 18, 2);
    if (packet.sequence == 0) fail(ErrorCode::Sequence, "MoldUDP64 sequences begin at one");
    packet.kind = count == 0 ? PacketKind::Heartbeat : count == 65535 ? PacketKind::EndOfSession : PacketKind::Data;
    if (packet.kind != PacketKind::Data) {
        if (p.size() != 20) fail(ErrorCode::WrongLength, "control packet contains message blocks");
        return packet;
    }
    if (count > std::numeric_limits<std::uint64_t>::max() - packet.sequence)
        fail(ErrorCode::Sequence, "MoldUDP64 sequence overflow");
    std::size_t offset = 20;
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto length = static_cast<std::size_t>(be(p, offset, 2));
        offset += 2;
        if (length > p.size() - offset) fail(ErrorCode::Truncated, "truncated MoldUDP64 message block");
        packet.messages.push_back(p.subspan(offset, length));
        offset += length;
    }
    if (offset != p.size()) fail(ErrorCode::WrongLength, "trailing bytes in MoldUDP64 packet");
    return packet;
}

std::array<std::uint8_t, 20> RecoveryRequest::bytes() const {
    if (session.size() != 10 || sequence == 0 || count == 0 || count == 65535)
        fail(ErrorCode::InvalidField, "invalid retransmission request");
    if (count > std::numeric_limits<std::uint64_t>::max() - sequence)
        fail(ErrorCode::Sequence, "retransmission request sequence overflow");
    std::array<std::uint8_t, 20> result{};
    std::copy(session.begin(), session.end(), result.begin());
    writeInteger(result, 10, 8, sequence);
    writeInteger(result, 18, 2, count);
    return result;
}

void MoldItchFeed::beginSession(std::string session) {
    if (session.size() != 10) fail(ErrorCode::Session, "MoldUDP64 session must contain ten bytes");
    *this = MoldItchFeed{};
    session_ = std::move(session);
}

bool MoldItchFeed::healthy() const noexcept {
    return !faulted_ && observedData_ && !endSequence_ && book_.started() && !book_.ended() && nextSequence_ >= highWater_;
}

bool MoldItchFeed::freshOrderAllowed(std::uint16_t locate) const noexcept {
    return healthy() && book_.tradingAllowed(locate);
}

std::optional<RecoveryRequest> MoldItchFeed::recoveryRequest() const {
    if (faulted_ || !session_ || nextSequence_ >= highWater_) return std::nullopt;
    return RecoveryRequest{*session_, nextSequence_,
        static_cast<std::uint16_t>(std::min<std::uint64_t>(highWater_ - nextSequence_, 65534))};
}

FeedUpdate MoldItchFeed::ingest(Bytes datagram) {
    if (faulted_) fail(ErrorCode::Faulted, "feed fault is latched; begin an explicit new session");
    try {
        const auto p = decodeMoldPacket(datagram);
        if (session_ && *session_ != p.session) fail(ErrorCode::Session, "unexpected MoldUDP64 session");
        if (!session_) session_ = p.session;
        FeedUpdate result;
        result.heartbeat = p.kind == PacketKind::Heartbeat;
        result.endOfSession = p.kind == PacketKind::EndOfSession;
        const auto end = p.sequence + static_cast<std::uint64_t>(p.messages.size());
        if (endSequence_ && end > *endSequence_) fail(ErrorCode::Session, "data beyond MoldUDP64 session end");
        if (result.endOfSession) {
            if (end < nextSequence_ || end < highWater_ || (endSequence_ && end != *endSequence_))
                fail(ErrorCode::Session, "inconsistent MoldUDP64 end marker");
            endSequence_ = end;
        }
        highWater_ = std::max(highWater_, end);
        if (p.kind == PacketKind::Data && p.sequence <= nextSequence_) {
            const auto skip = std::min<std::uint64_t>(nextSequence_ - p.sequence, p.messages.size());
            result.duplicates = static_cast<std::size_t>(skip);
            // Validate the whole new suffix against a copy before publishing any state.
            // This also makes a bad second message leave the entire datagram unapplied.
            auto candidate = book_.transactionalClone();
            for (std::size_t i = result.duplicates; i < p.messages.size(); ++i) {
                const auto execution = candidate.apply(decodePayload(p.messages[i]));
                if (execution) result.executions.push_back(*execution);
                ++result.applied;
            }
            if (result.applied != 0) {
                candidate.commitStagedOrderIds();
                book_ = std::move(candidate);
                nextSequence_ += static_cast<std::uint64_t>(result.applied);
                observedData_ = true;
            }
        }
        result.gap = nextSequence_ < highWater_;
        return result;
    } catch (...) {
        faulted_ = true;
        throw;
    }
}

std::uint64_t readItchFile(const std::filesystem::path& path, const MessageVisitor& visitor, FileLimits limits) {
    std::ifstream input(path, std::ios::binary);
    if (!input) fail(ErrorCode::Io, "cannot open ITCH file: " + path.string());
    std::uint64_t consumed = 0, count = 0;
    while (true) {
        std::array<std::uint8_t, 2> prefix{};
        input.read(reinterpret_cast<char*>(prefix.data()), 1);
        if (input.gcount() == 0) {
            if (input.bad() || !input.eof()) fail(ErrorCode::Io, "error reading ITCH file");
            break;
        }
        if (consumed > limits.maxBytes || limits.maxBytes - consumed < 2)
            fail(ErrorCode::Limit, "ITCH file exceeds byte limit");
        input.read(reinterpret_cast<char*>(prefix.data() + 1), 1);
        if (input.gcount() != 1) fail(ErrorCode::Truncated, "truncated ITCH length prefix");
        consumed += 2;
        const auto length = static_cast<std::size_t>(be(prefix, 0, 2));
        if (length == 0) fail(ErrorCode::WrongLength, "zero ITCH record length");
        if (length > limits.maxPayloadBytes || length > limits.maxBytes - consumed || count >= limits.maxMessages)
            fail(ErrorCode::Limit, "ITCH replay exceeds configured bound");
        std::vector<std::uint8_t> payload(length);
        input.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(length));
        if (input.gcount() != static_cast<std::streamsize>(length)) fail(ErrorCode::Truncated, "truncated ITCH file payload");
        consumed += length;
        const auto message = decodePayload(payload);
        visitor(++count, message);
    }
    return count;
}

} // namespace quant::itch

namespace quant {
namespace {

Json levelsJson(const std::vector<Level>& levels) {
    auto array = Json::array();
    for (const auto& level : levels)
        array.push_back({{"price_ticks", level.priceTicks}, {"quantity", level.quantity}, {"orders", level.orderCount}});
    return array;
}

std::string describe(const itch::Message& m) {
    switch (m.type) {
    case 'S': return "System event " + std::string(1, m.eventCode);
    case 'R': return "Directory " + m.stock;
    case 'H': return m.stock + " trading state " + std::string(1, m.tradingState);
    case 'A': case 'F': return "Add order " + std::to_string(m.orderId);
    case 'E': case 'C': return "Execute " + std::to_string(m.quantity) + " from order " + std::to_string(m.orderId);
    case 'X': return "Cancel " + std::to_string(m.quantity) + " from order " + std::to_string(m.orderId);
    case 'D': return "Delete order " + std::to_string(m.orderId);
    case 'U': return "Replace order " + std::to_string(m.orderId) + " with " + std::to_string(m.newOrderId);
    default: return "Unsupported";
    }
}

} // namespace

Json replayItchFile(const std::filesystem::path& path) {
    itch::ReconstructionBook book;
    Json result = {{"schema_version", 1}, {"mode", "historical_reconstruction"},
        {"source", path.generic_string()}, {"price_scale", itch::priceScale},
        {"supported_types", Json::array()}, {"events", Json::array()}};
    for (const auto type : itch::supportedTypes) result["supported_types"].push_back(std::string(1, type));
    std::uint16_t displayedLocate = 0;
    itch::FileLimits limits;
    limits.maxMessages = 5000;
    itch::readItchFile(path, [&](std::uint64_t seq, const itch::Message& m) {
        const auto execution = book.apply(m);
        if (m.stockLocate != 0) displayedLocate = m.stockLocate;
        Json event = {{"seq", seq}, {"time_ns", m.timeNs}, {"type", std::string(1, m.type)},
            {"description", describe(m)}, {"stock_locate", m.stockLocate}, {"view_stock_locate", displayedLocate},
            {"bids", levelsJson(book.bidLevels(displayedLocate))}, {"asks", levelsJson(book.askLevels(displayedLocate))},
            {"live_orders", book.liveOrderCount()}};
        if (displayedLocate != 0) event["stock"] = book.instruments().at(displayedLocate).stock;
        if (m.type == 'H') { event["trading_state"] = std::string(1, m.tradingState); event["reason"] = m.reason; }
        if (m.type == 'S') event["event_code"] = std::string(1, m.eventCode);
        if (execution) event["execution"] = {{"order_id", execution->orderId}, {"match_number", execution->matchNumber},
            {"quantity", execution->quantity}, {"price_ticks", execution->priceTicks}, {"printable", execution->printable}};
        result["events"].push_back(std::move(event));
    }, limits);
    if (!book.started()) throw itch::ProtocolError(itch::ErrorCode::Session, "empty or uninitialized ITCH replay");
    result["summary"] = {{"messages", book.messageCount()}, {"live_orders", book.liveOrderCount()},
        {"executed_quantity", book.executedQuantity()}, {"unsupported", 0}, {"session_ended", book.ended()}};
    return result;
}

void writeItchDemo(const std::filesystem::path& path) {
    // Literal payload bytes independently transcribed from the published offsets.
    // No production ITCH encoder is used to create the fixture oracle.
    static constexpr std::string_view records[] = {
        "53 0000 0001 000000000001 4f",
        "52 0001 0002 000000000002 5445535420202020 51 4e 00000064 4e 43 2020 54 4e 4e 31 4e 00000001 4e",
        "48 0001 0003 000000000003 5445535420202020 54 20 20202020",
        "53 0000 0004 000000000004 53",
        "53 0000 0005 000000000005 51",
        "41 0001 0006 000000000006 0000000000000065 42 00000064 5445535420202020 000f4241",
        "46 0001 0007 000000000007 0000000000000066 53 00000050 5445535420202020 000f4237 41424344",
        "41 0001 0008 000000000008 0000000000000067 42 00000014 5445535420202020 000f4241",
        "45 0001 0009 000000000009 0000000000000065 0000001e 00000000000003e9",
        "43 0001 000a 00000000000a 0000000000000066 0000000a 00000000000003ea 4e 000f4232",
        "58 0001 000b 00000000000b 0000000000000065 00000014",
        "55 0001 000c 00000000000c 0000000000000067 00000000000000c9 00000028 000f423c",
        "44 0001 000d 00000000000d 0000000000000065",
        "48 0001 000e 00000000000e 5445535420202020 48 20 54312020",
        "53 0000 000f 00000000000f 4d",
        "53 0000 0010 000000000010 45",
        "53 0000 0011 000000000011 43"
    };
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) throw itch::ProtocolError(itch::ErrorCode::Io, "cannot create ITCH demo: " + path.string());
    for (const auto record : records) {
        std::vector<std::uint8_t> payload;
        int high = -1;
        for (const char ch : record) {
            if (ch == ' ') continue;
            const int digit = ch >= '0' && ch <= '9' ? ch - '0' : ch - 'a' + 10;
            if (high < 0) high = digit;
            else { payload.push_back(static_cast<std::uint8_t>(high * 16 + digit)); high = -1; }
        }
        const std::array<char, 2> prefix{static_cast<char>(payload.size() >> 8U), static_cast<char>(payload.size() & 255U)};
        output.write(prefix.data(), 2);
        output.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    }
    output.close();
    if (!output) throw itch::ProtocolError(itch::ErrorCode::Io, "failed writing ITCH demo");
}

} // namespace quant
