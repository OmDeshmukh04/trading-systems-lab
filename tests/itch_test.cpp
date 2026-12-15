#include "Itch.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>

namespace {
using namespace quant::itch;
using Buffer = std::vector<std::uint8_t>;

const auto fixtureDirectory = std::filesystem::path(__FILE__).parent_path() / "fixtures" / "itch";

Buffer hex(std::string_view text) {
    Buffer result;
    int high = -1;
    for (char ch : text) {
        if (ch == ' ') continue;
        const int digit = ch >= '0' && ch <= '9' ? ch - '0' : ch - 'a' + 10;
        if (digit < 0 || digit > 15) throw std::runtime_error("bad test hex literal");
        if (high < 0) high = digit;
        else { result.push_back(static_cast<std::uint8_t>(high * 16 + digit)); high = -1; }
    }
    if (high != -1) throw std::runtime_error("odd test hex literal");
    return result;
}

std::vector<Buffer> payloads() {
    std::ifstream input(fixtureDirectory / "demo.hex");
    if (!input) throw std::runtime_error("missing independent demo.hex fixture");
    std::vector<Buffer> result;
    for (std::string line; std::getline(input, line);) if (!line.empty()) result.push_back(hex(line));
    return result;
}

Buffer fileBytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("missing binary fixture");
    return Buffer(std::istreambuf_iterator<char>(file), {});
}

void put(Buffer& bytes, std::size_t offset, std::size_t width, std::uint64_t value) {
    for (std::size_t i = 0; i < width; ++i)
        bytes.at(offset + i) = static_cast<std::uint8_t>(value >> (8 * (width - i - 1)));
}

Buffer packet(std::uint64_t seq, const std::vector<Buffer>& messages,
              std::string session = "SESSION001", std::optional<std::uint16_t> control = {}) {
    Buffer result(20);
    std::copy(session.begin(), session.end(), result.begin());
    put(result, 10, 8, seq);
    put(result, 18, 2, control.value_or(static_cast<std::uint16_t>(messages.size())));
    for (const auto& message : messages) {
        result.push_back(static_cast<std::uint8_t>(message.size() >> 8));
        result.push_back(static_cast<std::uint8_t>(message.size()));
        result.insert(result.end(), message.begin(), message.end());
    }
    return result;
}

void expectError(const std::function<void()>& action, ErrorCode expected) {
    try { action(); FAIL() << "expected ProtocolError"; }
    catch (const ProtocolError& error) { EXPECT_EQ(error.code(), expected) << error.what(); }
}

ReconstructionBook first(std::size_t count) {
    ReconstructionBook book;
    const auto data = payloads();
    for (std::size_t i = 0; i < count; ++i) book.apply(decodePayload(data.at(i)));
    return book;
}

void unchanged(ReconstructionBook& book, const Message& message, ErrorCode code) {
    const auto snapshot = book.snapshot();
    const auto instruments = book.instruments();
    const auto executed = book.executedQuantity();
    const auto count = book.messageCount();
    const auto started = book.started(), ended = book.ended(), trading = book.tradingAllowed(1);
    expectError([&] { book.apply(message); }, code);
    EXPECT_EQ(book.snapshot(), snapshot);
    EXPECT_EQ(book.instruments(), instruments);
    EXPECT_EQ(book.executedQuantity(), executed);
    EXPECT_EQ(book.messageCount(), count);
    EXPECT_EQ(book.started(), started);
    EXPECT_EQ(book.ended(), ended);
    EXPECT_EQ(book.tradingAllowed(1), trading);
}

class TemporaryFile {
public:
    TemporaryFile() {
        path = std::filesystem::temp_directory_path() /
            ("quant-itch-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".itch");
    }
    ~TemporaryFile() { std::error_code ignored; std::filesystem::remove(path, ignored); }
    std::filesystem::path path;
};

TEST(ItchPayload, ExactLengthsAndEveryTruncation) {
    const std::map<char, std::size_t> lengths{{'S',12},{'R',39},{'A',36},{'F',40},{'E',31},
        {'C',36},{'X',23},{'D',19},{'U',35},{'H',25}};
    for (const auto& bytes : payloads()) {
        SCOPED_TRACE(static_cast<char>(bytes[0]));
        EXPECT_EQ(bytes.size(), lengths.at(static_cast<char>(bytes[0])));
        EXPECT_EQ(payloadLength(static_cast<char>(bytes[0])), bytes.size());
        EXPECT_NO_THROW(decodePayload(bytes));
        for (std::size_t i = 0; i < bytes.size(); ++i)
            EXPECT_THROW(decodePayload(Bytes(bytes).first(i)), ProtocolError) << "prefix " << i;
        auto extra = bytes;
        extra.push_back(0);
        expectError([&] { decodePayload(extra); }, ErrorCode::WrongLength);
    }
}

TEST(ItchPayload, AllUnsignedWidthsBigEndianAndSixByteTimestamp) {
    auto data = payloads();
    auto add = data[5];
    put(add, 1, 2, 65535);
    put(add, 3, 2, 65534);
    put(add, 5, 6, 0x010203040506ULL);
    put(add, 11, 8, 0xfedcba9876543210ULL);
    put(add, 20, 4, 0xffffffffULL);
    put(add, 32, 4, 2000000000U);
    const auto m = decodePayload(add);
    EXPECT_EQ(m.stockLocate, 65535);
    EXPECT_EQ(m.trackingNumber, 65534);
    EXPECT_EQ(m.timeNs, 0x010203040506ULL);
    EXPECT_EQ(m.orderId, 0xfedcba9876543210ULL);
    EXPECT_EQ(m.quantity, std::numeric_limits<std::uint32_t>::max());
    EXPECT_EQ(m.priceTicks, 2000000000U);
    auto execute = data[8];
    put(execute, 23, 8, 0xffffffffffffffffULL);
    EXPECT_EQ(decodePayload(execute).matchNumber, std::numeric_limits<std::uint64_t>::max());
    auto directory = data[1];
    put(directory, 21, 4, 0xffffffffULL);
    put(directory, 34, 4, 0x80000001ULL);
    EXPECT_EQ(decodePayload(directory).directory.roundLotSize, 0xffffffffU);
    EXPECT_EQ(decodePayload(directory).directory.etpLeverageFactor, 0x80000001U);
    put(add, 5, 6, 86399999999999ULL);
    EXPECT_NO_THROW(decodePayload(add));
    put(add, 5, 6, 86400000000000ULL);
    expectError([&] { decodePayload(add); }, ErrorCode::InvalidField);
    put(add, 5, 6, 0xffffffffffffULL);
    expectError([&] { decodePayload(add); }, ErrorCode::InvalidField);
}

TEST(ItchPayload, ExplicitFieldsAndFourDecimalPrices) {
    const auto data = payloads();
    const auto r = decodePayload(data[1]);
    EXPECT_EQ(r.stock, "TEST");
    EXPECT_EQ(r.directory.marketCategory, 'Q');
    EXPECT_EQ(r.directory.financialStatus, 'N');
    EXPECT_EQ(r.directory.roundLotSize, 100U);
    EXPECT_EQ(r.directory.roundLotsOnly, 'N');
    EXPECT_EQ(r.directory.issueClassification, 'C');
    EXPECT_EQ(r.directory.issueSubtype, "  ");
    EXPECT_EQ(r.directory.authenticity, 'T');
    EXPECT_EQ(r.directory.shortSaleThreshold, 'N');
    EXPECT_EQ(r.directory.ipoFlag, 'N');
    EXPECT_EQ(r.directory.luldTier, '1');
    EXPECT_EQ(r.directory.etpFlag, 'N');
    EXPECT_EQ(r.directory.etpLeverageFactor, 1U);
    EXPECT_EQ(r.directory.inverse, 'N');
    EXPECT_EQ(decodePayload(data[5]).priceTicks, 1000001U);
    EXPECT_EQ(decodePayload(data[6]).attribution, "ABCD");
    EXPECT_EQ(decodePayload(data[9]).priceTicks, 999986U);
    EXPECT_EQ(decodePayload(data[9]).printable, 'N');
    EXPECT_EQ(decodePayload(data[11]).orderId, 103U);
    EXPECT_EQ(decodePayload(data[11]).newOrderId, 201U);
    EXPECT_EQ(decodePayload(data[11]).quantity, 40U);
    EXPECT_EQ(decodePayload(data[11]).priceTicks, 999996U);
    EXPECT_EQ(decodePayload(data[13]).reason, "T1  ");
}

TEST(ItchPayload, InvalidEnumsSymbolsPricesAndUnsupportedFailClosed) {
    const auto data = payloads();
    for (auto mutation : std::vector<std::pair<std::size_t, std::size_t>>{{5,19},{9,31},{13,19},{0,11}}) {
        auto bytes = data[mutation.first];
        bytes[mutation.second] = '?';
        expectError([&] { decodePayload(bytes); }, ErrorCode::InvalidField);
    }
    auto bytes = data[5];
    put(bytes, 20, 4, 0);
    expectError([&] { decodePayload(bytes); }, ErrorCode::InvalidField);
    bytes = data[5];
    put(bytes, 32, 4, 2000000001U);
    expectError([&] { decodePayload(bytes); }, ErrorCode::InvalidField);
    bytes = data[5];
    bytes[24] = 255;
    expectError([&] { decodePayload(bytes); }, ErrorCode::InvalidField);
    bytes = data[5];
    std::fill(bytes.begin() + 24, bytes.begin() + 32, ' ');
    expectError([&] { decodePayload(bytes); }, ErrorCode::InvalidField);
    bytes = data[0]; bytes[2] = 1;
    expectError([&] { decodePayload(bytes); }, ErrorCode::InvalidField);
    bytes = data[5]; bytes[2] = 0;
    expectError([&] { decodePayload(bytes); }, ErrorCode::InvalidField);
    for (char type : std::string("PQBYL VWKJhIN?")) {
        bytes = data[5]; bytes[0] = static_cast<std::uint8_t>(type);
        expectError([&] { decodePayload(bytes); }, ErrorCode::UnsupportedType);
        EXPECT_FALSE(payloadLength(type));
    }
}

TEST(ItchReconstruction, CrossedAddsNeverInventExecutionsAndLevelsAggregate) {
    auto book = first(8);
    EXPECT_EQ(book.executedQuantity(), 0U);
    EXPECT_EQ(book.liveOrderCount(), 3U);
    EXPECT_EQ(book.bidLevels(1), (std::vector<quant::Level>{{1000001, 120, 2}}));
    EXPECT_EQ(book.askLevels(1), (std::vector<quant::Level>{{999991, 80, 1}}));
    EXPECT_TRUE(book.tradingAllowed(1));
}

TEST(ItchReconstruction, ExactOutcomesExecutionPricePrintableAndReplacement) {
    auto book = first(8);
    const auto data = payloads();
    const auto e = book.apply(decodePayload(data[8]));
    ASSERT_TRUE(e);
    EXPECT_EQ(*e, (Execution{101,1001,9,1,30,1000001,true}));
    const auto c = book.apply(decodePayload(data[9]));
    ASSERT_TRUE(c);
    EXPECT_EQ(*c, (Execution{102,1002,10,1,10,999986,false}));
    ASSERT_TRUE(book.find(102));
    EXPECT_EQ(book.find(102)->order.priceTicks, 999991);
    EXPECT_EQ(book.find(102)->order.quantity, 70U);
    EXPECT_FALSE(book.apply(decodePayload(data[10])));
    EXPECT_EQ(book.find(101)->order.quantity, 50U);
    book.apply(decodePayload(data[11]));
    EXPECT_FALSE(book.find(103));
    ASSERT_TRUE(book.find(201));
    EXPECT_EQ(book.find(201)->order, (quant::Order{201,quant::Side::Buy,999996,40,12}));
    for (std::size_t i = 12; i < data.size(); ++i) book.apply(decodePayload(data[i]));
    EXPECT_EQ(book.snapshot(), (std::vector<ReconstructedOrder>{
        {{102,quant::Side::Sell,999991,70,7},1,"ABCD"}, {{201,quant::Side::Buy,999996,40,12},1,""}}));
    EXPECT_EQ(book.executedQuantity(), 40U);
    EXPECT_EQ(book.messageCount(), 17U);
    EXPECT_TRUE(book.ended());
    EXPECT_FALSE(book.tradingAllowed(1));
}

TEST(ItchReconstruction, FullExecutionAndFullCancelEraseAndAttributionSurvivesReplace) {
    auto book = first(8);
    const auto data = payloads();
    auto e = decodePayload(data[8]); e.quantity = 100;
    book.apply(e);
    EXPECT_FALSE(book.find(101));
    auto x = decodePayload(data[10]); x.orderId = 103; x.quantity = 20;
    book.apply(x);
    EXPECT_FALSE(book.find(103));
    auto u = decodePayload(data[11]); u.orderId = 102;
    book.apply(u);
    ASSERT_TRUE(book.find(201));
    EXPECT_EQ(book.find(201)->attribution, "ABCD");
    EXPECT_EQ(book.find(201)->order.side, quant::Side::Sell);
    EXPECT_EQ(book.find(201)->stockLocate, 1);
}

TEST(ItchReconstruction, RejectedUpdatesNeverMutateOrdersDirectoryOrCounters) {
    auto book = first(8);
    const auto data = payloads();
    unchanged(book, decodePayload(data[5]), ErrorCode::DuplicateOrder);
    for (const std::size_t index : {8U,9U,10U,11U,12U}) {
        auto m = decodePayload(data[index]); m.orderId = 999;
        unchanged(book, m, ErrorCode::UnknownOrder);
    }
    for (const std::size_t index : {8U,9U,10U}) {
        auto m = decodePayload(data[index]); m.quantity = 1000;
        unchanged(book, m, ErrorCode::ExcessQuantity);
        m.quantity = 0;
        unchanged(book, m, ErrorCode::InvalidField);
    }
    auto u = decodePayload(data[11]); u.newOrderId = 101;
    unchanged(book, u, ErrorCode::DuplicateOrder);
    u.newOrderId = u.orderId;
    unchanged(book, u, ErrorCode::DuplicateOrder);
    auto add = decodePayload(data[5]); add.orderId = 202; add.stock = "WRONG";
    unchanged(book, add, ErrorCode::SymbolMismatch);
    add.stockLocate = 99;
    unchanged(book, add, ErrorCode::UnknownLocate);
    auto d = decodePayload(data[12]); book.apply(d);
    unchanged(book, decodePayload(data[5]), ErrorCode::DuplicateOrder);
    u.newOrderId = 101;
    unchanged(book, u, ErrorCode::DuplicateOrder);
    auto unsupported = decodePayload(data[5]); unsupported.type = 'P';
    unchanged(book, unsupported, ErrorCode::UnsupportedType);
}

TEST(ItchReconstruction, DirectorySessionAndTradingControls) {
    ReconstructionBook book;
    const auto data = payloads();
    unchanged(book, decodePayload(data[1]), ErrorCode::Session);
    unchanged(book, decodePayload(data[3]), ErrorCode::Session);
    book.apply(decodePayload(data[0]));
    unchanged(book, decodePayload(data[0]), ErrorCode::Session);
    book.apply(decodePayload(data[1]));
    EXPECT_FALSE(book.tradingAllowed(1));
    auto directory = decodePayload(data[1]);
    unchanged(book, directory, ErrorCode::UnknownLocate);
    directory.stockLocate = 2;
    unchanged(book, directory, ErrorCode::SymbolMismatch);
    directory.stock = "OTHER";
    book.apply(directory);
    book.apply(decodePayload(data[2]));
    EXPECT_FALSE(book.tradingAllowed(1));
    book.apply(decodePayload(data[4]));
    EXPECT_TRUE(book.tradingAllowed(1));
    EXPECT_FALSE(book.tradingAllowed(2));
    book.apply(decodePayload(data[5]));
    auto wrong = decodePayload(data[12]); wrong.stockLocate = 2;
    unchanged(book, wrong, ErrorCode::SymbolMismatch);
    for (char state : std::string("HPQ")) {
        auto h = decodePayload(data[2]); h.tradingState = state;
        book.apply(h); EXPECT_FALSE(book.tradingAllowed(1));
    }
    book.apply(decodePayload(data[16]));
    unchanged(book, decodePayload(data[12]), ErrorCode::Session);
    book.reset();
    EXPECT_EQ(book.liveOrderCount(), 0U);
    EXPECT_TRUE(book.instruments().empty());
    EXPECT_EQ(book.messageCount(), 0U);
    EXPECT_FALSE(book.started());
    EXPECT_NO_THROW(book.apply(decodePayload(data[0])));
}

TEST(ItchReconstruction, MultipleInstrumentsStaySeparateAndLevelSumsAre64Bit) {
    auto book = first(5);
    auto data = payloads();
    auto d = decodePayload(data[1]); d.stockLocate = 65535; d.stock = "OTHER";
    book.apply(d);
    auto add = decodePayload(data[5]); add.quantity = 0xffffffffU;
    book.apply(add);
    add.orderId = 102; book.apply(add);
    EXPECT_EQ(book.bidLevels(1).front().quantity, 8589934590ULL);
    add.orderId = 103; add.stockLocate = 65535; add.stock = "OTHER"; add.priceTicks = 3;
    book.apply(add);
    EXPECT_EQ(book.bidLevels(65535), (std::vector<quant::Level>{{3,4294967295ULL,1}}));
    EXPECT_EQ(book.bidLevels(1).size(), 1U);
}

TEST(MoldFraming, IndependentHeaderAndBlockValuesIncludingUnsignedSequence) {
    const auto bytes = hex("4142434445464748494a fedcba9876543210 0002 0001 53 0002 0102");
    const auto p = decodeMoldPacket(bytes);
    EXPECT_EQ(p.session, "ABCDEFGHIJ");
    EXPECT_EQ(p.sequence, 0xfedcba9876543210ULL);
    ASSERT_EQ(p.messages.size(), 2U);
    EXPECT_EQ(Buffer(p.messages[0].begin(), p.messages[0].end()), hex("53"));
    EXPECT_EQ(Buffer(p.messages[1].begin(), p.messages[1].end()), hex("0102"));
    EXPECT_EQ(p.kind, PacketKind::Data);
    const auto empty = packet(1, {Buffer{}});
    const auto withEmptyBlock = decodeMoldPacket(empty);
    ASSERT_EQ(withEmptyBlock.messages.size(), 1U);
    EXPECT_TRUE(withEmptyBlock.messages[0].empty());
}

TEST(MoldFraming, EveryTruncationTrailingBytesCountsAndBounds) {
    auto bytes = packet(1, payloads());
    for (std::size_t n = 0; n < bytes.size(); ++n)
        EXPECT_THROW(decodeMoldPacket(Bytes(bytes).first(n)), ProtocolError) << n;
    bytes.push_back(0);
    expectError([&] { decodeMoldPacket(bytes); }, ErrorCode::WrongLength);
    bytes = packet(1, {payloads()[0]});
    put(bytes, 18, 2, 2);
    EXPECT_THROW(decodeMoldPacket(bytes), ProtocolError);
    bytes = packet(1, {payloads()[0]});
    expectError([&] { decodeMoldPacket(bytes, bytes.size() - 1); }, ErrorCode::Limit);
    bytes = packet(std::numeric_limits<std::uint64_t>::max(), {payloads()[0]});
    expectError([&] { decodeMoldPacket(bytes); }, ErrorCode::Sequence);
    bytes = packet(0, {});
    expectError([&] { decodeMoldPacket(bytes); }, ErrorCode::Sequence);
    for (const std::uint16_t control : {std::uint16_t{0}, std::uint16_t{65535}}) {
        bytes = packet(1, {}, "SESSION001", control);
        EXPECT_NO_THROW(decodeMoldPacket(bytes));
        bytes.push_back(0);
        expectError([&] { decodeMoldPacket(bytes); }, ErrorCode::WrongLength);
    }
}

TEST(MoldFeed, DuplicatesAndOverlapsApplyOnlyNewSuffix) {
    const auto data = payloads();
    MoldItchFeed feed;
    EXPECT_FALSE(feed.healthy());
    auto r = feed.ingest(packet(1, {data.begin(), data.begin() + 6}));
    EXPECT_EQ(r.applied, 6U);
    EXPECT_TRUE(feed.healthy());
    EXPECT_TRUE(feed.freshOrderAllowed(1));
    r = feed.ingest(packet(1, {data.begin(), data.begin() + 6}));
    EXPECT_EQ(r.applied, 0U); EXPECT_EQ(r.duplicates, 6U);
    r = feed.ingest(packet(5, {data.begin() + 4, data.begin() + 10}));
    EXPECT_EQ(r.applied, 4U); EXPECT_EQ(r.duplicates, 2U);
    EXPECT_EQ(r.executions.size(), 2U);
    EXPECT_EQ(feed.book().executedQuantity(), 40U);
    EXPECT_EQ(feed.nextSequence(), 11U);
    feed.ingest(packet(9, {data[8], data[9]}));
    EXPECT_EQ(feed.book().executedQuantity(), 40U);
    EXPECT_TRUE(feed.healthy());
}

TEST(MoldFeed, GapsRetransmissionsAndHighWaterPreventPrematureFreshOrders) {
    const auto data = payloads();
    MoldItchFeed feed;
    feed.ingest(packet(1, {data.begin(), data.begin() + 6}));
    const auto before = feed.book().snapshot();
    auto r = feed.ingest(packet(9, {data[8], data[9]}));
    EXPECT_TRUE(r.gap); EXPECT_EQ(r.applied, 0U);
    EXPECT_EQ(feed.book().snapshot(), before);
    EXPECT_FALSE(feed.healthy()); EXPECT_FALSE(feed.freshOrderAllowed(1));
    ASSERT_TRUE(feed.recoveryRequest());
    EXPECT_EQ(feed.recoveryRequest()->sequence, 7U);
    EXPECT_EQ(feed.recoveryRequest()->count, 4U);
    feed.ingest(packet(7, {data[6]}));
    EXPECT_FALSE(feed.healthy());
    feed.ingest(packet(8, {data[7]}));
    EXPECT_FALSE(feed.healthy()); // Dropped ahead-of-gap packet must also be replayed.
    feed.ingest(packet(9, {data[8], data[9]}));
    EXPECT_TRUE(feed.healthy()); EXPECT_TRUE(feed.freshOrderAllowed(1));
    EXPECT_FALSE(feed.recoveryRequest());
    EXPECT_EQ(feed.book().snapshot(), first(10).snapshot());
    EXPECT_EQ(feed.book().executedQuantity(), 40U);
}

TEST(MoldFeed, HeartbeatsDetectLossAndOldHeartbeatsCannotClearGap) {
    const auto data = payloads();
    MoldItchFeed feed;
    feed.ingest(packet(1, {}));
    EXPECT_FALSE(feed.healthy());
    feed.ingest(packet(1, {data.begin(), data.begin() + 8}));
    EXPECT_TRUE(feed.ingest(packet(11, {})).gap);
    EXPECT_FALSE(feed.healthy());
    feed.ingest(packet(9, {}));
    EXPECT_FALSE(feed.healthy());
    feed.ingest(packet(9, {data[8], data[9]}));
    EXPECT_TRUE(feed.healthy());
    const auto next = feed.nextSequence();
    EXPECT_TRUE(feed.ingest(packet(next, {})).heartbeat);
    EXPECT_EQ(feed.nextSequence(), next);
}

TEST(MoldFeed, LateJoinRequiresRecoveryFromOneAndRequestCountIsBounded) {
    MoldItchFeed feed;
    feed.ingest(packet(1000000, {}));
    EXPECT_FALSE(feed.healthy());
    ASSERT_TRUE(feed.recoveryRequest());
    EXPECT_EQ(feed.recoveryRequest()->sequence, 1U);
    EXPECT_EQ(feed.recoveryRequest()->count, 65534);
    const auto expected = hex("53455353494f4e303031 0000000000000001 fffe");
    const auto encoded = feed.recoveryRequest()->bytes();
    EXPECT_EQ(Buffer(encoded.begin(), encoded.end()), expected);
    EXPECT_THROW((RecoveryRequest{"short",1,1}.bytes()), ProtocolError);
    EXPECT_THROW((RecoveryRequest{"SESSION001",1,0}.bytes()), ProtocolError);
    EXPECT_THROW((RecoveryRequest{"SESSION001",1,65535}.bytes()), ProtocolError);
}

TEST(MoldFeed, EndMarkerRetainsMissingTailAndNeverReenablesApprovals) {
    const auto data = payloads();
    MoldItchFeed feed;
    feed.ingest(packet(1, {data.begin(), data.begin() + 8}));
    EXPECT_TRUE(feed.ingest(packet(11, {}, "SESSION001", 65535)).endOfSession);
    EXPECT_FALSE(feed.healthy());
    ASSERT_TRUE(feed.recoveryRequest());
    EXPECT_EQ(feed.recoveryRequest()->count, 2);
    feed.ingest(packet(9, {data[8], data[9]}));
    EXPECT_FALSE(feed.recoveryRequest());
    EXPECT_EQ(feed.book().executedQuantity(), 40U);
    EXPECT_FALSE(feed.healthy());
    EXPECT_FALSE(feed.freshOrderAllowed(1));
    EXPECT_NO_THROW(feed.ingest(packet(11, {}, "SESSION001", 65535)));
    EXPECT_NO_THROW(feed.ingest(packet(9, {data[8], data[9]})));
    expectError([&] { feed.ingest(packet(11, {data[10]})); }, ErrorCode::Session);
    EXPECT_EQ(feed.nextSequence(), 11U);
}

TEST(MoldFeed, SessionChangesLatchFaultUntilExplicitReset) {
    const auto data = payloads();
    MoldItchFeed feed;
    feed.beginSession("SESSION001");
    feed.ingest(packet(1, {data.begin(), data.begin() + 8}));
    const auto before = feed.book().snapshot();
    expectError([&] { feed.ingest(packet(9, {}, "SESSION002")); }, ErrorCode::Session);
    EXPECT_TRUE(feed.faulted()); EXPECT_FALSE(feed.healthy());
    EXPECT_EQ(feed.book().snapshot(), before);
    expectError([&] { feed.ingest(packet(9, {data[8]})); }, ErrorCode::Faulted);
    EXPECT_THROW(feed.beginSession("short"), ProtocolError);
    EXPECT_EQ(feed.book().snapshot(), before);
    feed.beginSession("SESSION002");
    EXPECT_FALSE(feed.healthy()); EXPECT_FALSE(feed.faulted());
    EXPECT_EQ(feed.nextSequence(), 1U); EXPECT_EQ(feed.book().liveOrderCount(), 0U);
    feed.ingest(packet(1, {data.begin(), data.begin() + 8}, "SESSION002"));
    EXPECT_TRUE(feed.healthy());
}

TEST(MoldFeed, InvalidSecondMessageLeavesEntireDatagramUnapplied) {
    const auto data = payloads();
    MoldItchFeed feed;
    feed.ingest(packet(1, {data.begin(), data.begin() + 8}));
    const auto before = feed.book().snapshot();
    auto broken = data[9]; put(broken, 19, 4, 1000);
    expectError([&] { feed.ingest(packet(9, {data[8], broken})); }, ErrorCode::ExcessQuantity);
    EXPECT_EQ(feed.book().snapshot(), before);
    EXPECT_EQ(feed.book().executedQuantity(), 0U);
    EXPECT_EQ(feed.book().messageCount(), 8U);
    EXPECT_EQ(feed.nextSequence(), 9U);
    EXPECT_FALSE(feed.healthy()); EXPECT_TRUE(feed.faulted());
}

TEST(MoldFeed, UnsupportedAndMalformedPayloadsFailClosed) {
    for (auto invalid : std::vector<Buffer>{hex("50"), Buffer{}, hex("53")}) {
        MoldItchFeed feed;
        const auto data = payloads();
        feed.ingest(packet(1, {data[0]}));
        EXPECT_THROW(feed.ingest(packet(2, {invalid})), ProtocolError);
        EXPECT_TRUE(feed.faulted()); EXPECT_FALSE(feed.healthy());
        EXPECT_EQ(feed.nextSequence(), 2U);
        EXPECT_EQ(feed.book().messageCount(), 1U);
    }
    MoldItchFeed malformed;
    EXPECT_THROW(malformed.ingest(hex("00")), ProtocolError);
    EXPECT_TRUE(malformed.faulted());
}

TEST(MoldFeed, IndependentRecoveryContainerReachesExpectedState) {
    const auto corpus = fileBytes(fixtureDirectory / "recovery.moldstream");
    MoldItchFeed feed;
    std::size_t offset = 0, datagrams = 0;
    while (offset < corpus.size()) {
        ASSERT_GE(corpus.size() - offset, 2U);
        const auto size = static_cast<std::size_t>((static_cast<unsigned>(corpus[offset]) << 8U) | corpus[offset + 1]);
        offset += 2;
        ASSERT_LE(size, corpus.size() - offset);
        feed.ingest(Bytes(corpus).subspan(offset, size));
        offset += size;
        ++datagrams;
        if (datagrams == 2 || datagrams == 3) { EXPECT_FALSE(feed.healthy()); }
        if (datagrams == 4 || datagrams == 5) { EXPECT_TRUE(feed.healthy()); }
    }
    EXPECT_EQ(datagrams, 6U);
    EXPECT_EQ(feed.nextSequence(), 11U);
    EXPECT_EQ(feed.book().snapshot(), first(10).snapshot());
    EXPECT_EQ(feed.book().executedQuantity(), 40U);
    EXPECT_FALSE(feed.healthy());
    EXPECT_FALSE(feed.recoveryRequest());
}

TEST(ItchFile, IndependentFixtureAndDemoWriterAreIdentical) {
    TemporaryFile output;
    quant::writeItchDemo(output.path);
    EXPECT_EQ(fileBytes(output.path), fileBytes(fixtureDirectory / "demo.itch"));
    ReconstructionBook book;
    const auto count = readItchFile(fixtureDirectory / "demo.itch", [&](std::uint64_t seq, const Message& m) {
        EXPECT_EQ(seq, book.messageCount() + 1); book.apply(m);
    });
    EXPECT_EQ(count, 17U);
    EXPECT_EQ(book.liveOrderCount(), 2U);
    EXPECT_EQ(book.executedQuantity(), 40U);
}

TEST(ItchFile, JsonContractExactDepthAndExecutionPrice) {
    const auto result = quant::replayItchFile(fixtureDirectory / "demo.itch");
    EXPECT_EQ(result.at("schema_version"), 1);
    EXPECT_EQ(result.at("mode"), "historical_reconstruction");
    EXPECT_EQ(result.at("price_scale"), 10000);
    EXPECT_EQ(result.at("supported_types").size(), 10U);
    EXPECT_EQ(result.at("events").size(), 17U);
    EXPECT_EQ(result.at("events")[7]["bids"][0]["quantity"], 120);
    EXPECT_EQ(result.at("events")[7]["bids"][0]["price_ticks"], 1000001);
    EXPECT_EQ(result.at("events")[9]["execution"]["price_ticks"], 999986);
    EXPECT_EQ(result.at("events")[9]["execution"]["printable"], false);
    EXPECT_EQ(result.at("events").back()["bids"][0]["price_ticks"], 999996);
    EXPECT_EQ(result.at("events").back()["asks"][0]["quantity"], 70);
    EXPECT_EQ(result.at("summary")["messages"], 17);
    EXPECT_EQ(result.at("summary")["live_orders"], 2);
    EXPECT_EQ(result.at("summary")["executed_quantity"], 40);
    EXPECT_EQ(result.at("summary")["unsupported"], 0);
    EXPECT_EQ(result.at("summary")["session_ended"], true);
}

TEST(ItchFile, MalformedRecordsNeverReachVisitor) {
    for (const auto& [name, code] : std::vector<std::pair<std::string, ErrorCode>>{
        {"truncated-prefix.itch",ErrorCode::Truncated}, {"truncated-payload.itch",ErrorCode::Truncated},
        {"zero-length.itch",ErrorCode::WrongLength}, {"unsupported.itch",ErrorCode::UnsupportedType}}) {
        SCOPED_TRACE(name);
        std::size_t visited = 0;
        expectError([&] { readItchFile(fixtureDirectory / name, [&](auto, const auto&) { ++visited; }); }, code);
        EXPECT_EQ(visited, 1U);
        EXPECT_THROW(quant::replayItchFile(fixtureDirectory / name), ProtocolError);
    }
}

TEST(ItchFile, BoundedReadEmptyFileAndMissingFile) {
    const auto visitor = [](auto, const auto&) {};
    FileLimits limits;
    limits.maxPayloadBytes = 11;
    expectError([&] { readItchFile(fixtureDirectory / "demo.itch", visitor, limits); }, ErrorCode::Limit);
    limits = {}; limits.maxMessages = 1;
    expectError([&] { readItchFile(fixtureDirectory / "demo.itch", visitor, limits); }, ErrorCode::Limit);
    limits = {}; limits.maxBytes = 13;
    expectError([&] { readItchFile(fixtureDirectory / "demo.itch", visitor, limits); }, ErrorCode::Limit);
    limits.maxBytes = fileBytes(fixtureDirectory / "demo.itch").size();
    EXPECT_EQ(readItchFile(fixtureDirectory / "demo.itch", visitor, limits), 17U);
    TemporaryFile empty;
    std::ofstream(empty.path, std::ios::binary).close();
    EXPECT_EQ(readItchFile(empty.path, visitor), 0U);
    expectError([&] { quant::replayItchFile(empty.path); }, ErrorCode::Session);
    expectError([&] { readItchFile(empty.path / "absent", visitor); }, ErrorCode::Io);
}

} // namespace
