#pragma once

#include "Json.hpp"
#include "OrderBook.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace quant::itch {

using Bytes = std::span<const std::uint8_t>;
inline constexpr std::uint32_t priceScale = 10000;
inline constexpr std::string_view supportedTypes = "SRAFECXDUH";

enum class ErrorCode {
    Truncated, WrongLength, UnsupportedType, InvalidField, Session,
    UnknownLocate, SymbolMismatch, DuplicateOrder, UnknownOrder,
    ExcessQuantity, Sequence, Limit, Io, Faulted
};

class ProtocolError : public std::runtime_error {
public:
    ProtocolError(ErrorCode code, const std::string& message);
    ErrorCode code() const noexcept { return code_; }
private:
    ErrorCode code_;
};

struct DirectoryFields {
    char marketCategory{}, financialStatus{}, roundLotsOnly{}, issueClassification{};
    std::string issueSubtype;
    char authenticity{}, shortSaleThreshold{}, ipoFlag{}, luldTier{}, etpFlag{}, inverse{};
    std::uint32_t roundLotSize{}, etpLeverageFactor{};
    bool operator==(const DirectoryFields&) const = default;
};

// Unused fields remain zero/empty. All numeric wire fields retain unsigned width.
struct Message {
    char type{};
    std::uint16_t stockLocate{}, trackingNumber{};
    std::uint64_t timeNs{}, orderId{}, newOrderId{}, matchNumber{};
    std::uint32_t quantity{}, priceTicks{};
    char side{}, eventCode{}, tradingState{}, printable{};
    std::string stock, attribution, reason;
    DirectoryFields directory;
    bool operator==(const Message&) const = default;
};

std::optional<std::size_t> payloadLength(char type) noexcept;
Message decodePayload(Bytes payload);

struct ReconstructedOrder {
    Order order;
    std::uint16_t stockLocate{};
    std::string attribution;
    bool operator==(const ReconstructedOrder&) const = default;
};

struct Instrument {
    std::string stock;
    DirectoryFields directory;
    char tradingState{'H'};
    std::string reason;
    bool operator==(const Instrument&) const = default;
};

struct Execution {
    std::uint64_t orderId{}, matchNumber{}, timeNs{};
    std::uint16_t stockLocate{};
    std::uint32_t quantity{}, priceTicks{};
    bool printable{};
    bool operator==(const Execution&) const = default;
};

// Historical state only; never calls the matching engine. Single-writer API.
class ReconstructionBook {
public:
    ReconstructionBook() = default;
    ReconstructionBook(const ReconstructionBook& other);
    ReconstructionBook& operator=(const ReconstructionBook& other);
    ReconstructionBook(ReconstructionBook&&) noexcept = default;
    ReconstructionBook& operator=(ReconstructionBook&&) noexcept = default;
    std::optional<Execution> apply(const Message& message);
    void reset();
    std::optional<ReconstructedOrder> find(std::uint64_t id) const;
    std::vector<ReconstructedOrder> snapshot() const;
    std::vector<Level> bidLevels(std::uint16_t locate) const;
    std::vector<Level> askLevels(std::uint16_t locate) const;
    const std::map<std::uint16_t, Instrument>& instruments() const noexcept { return instruments_; }
    std::size_t liveOrderCount() const noexcept { return orders_.size(); }
    std::uint64_t executedQuantity() const noexcept { return executedQuantity_; }
    std::uint64_t messageCount() const noexcept { return messageCount_; }
    bool started() const noexcept { return started_; }
    bool ended() const noexcept { return ended_; }
    bool tradingAllowed(std::uint16_t locate) const noexcept;
private:
    friend class MoldItchFeed;
    std::vector<Level> levels(std::uint16_t locate, Side side) const;
    ReconstructionBook transactionalClone() const;
    void commitStagedOrderIds();
    bool hasUsedOrderId(std::uint64_t id) const;
    std::map<std::uint64_t, ReconstructedOrder> orders_;
    std::shared_ptr<std::set<std::uint64_t>> usedOrderIds_{std::make_shared<std::set<std::uint64_t>>()};
    std::set<std::uint64_t> stagedOrderIds_;
    std::map<std::uint16_t, Instrument> instruments_;
    std::uint64_t executedQuantity_{}, messageCount_{};
    bool started_{}, ended_{}, marketOpen_{}, stageOrderIds_{};
};

enum class PacketKind { Data, Heartbeat, EndOfSession };
struct MoldPacket {
    std::string session; // Exact ten bytes, including padding.
    std::uint64_t sequence{};
    PacketKind kind{};
    std::vector<Bytes> messages; // Views borrow the caller's datagram.
};

MoldPacket decodeMoldPacket(Bytes datagram, std::size_t maxDatagramBytes = 65507);

struct RecoveryRequest {
    std::string session;
    std::uint64_t sequence{};
    std::uint16_t count{};
    std::array<std::uint8_t, 20> bytes() const;
};

struct FeedUpdate {
    std::size_t applied{}, duplicates{};
    bool gap{}, heartbeat{}, endOfSession{};
    std::vector<Execution> executions;
};

class MoldItchFeed {
public:
    // New sessions start at sequence 1 and require ITCH S/O. No snapshot bootstrap.
    void beginSession(std::string session);
    FeedUpdate ingest(Bytes datagram);
    bool healthy() const noexcept;
    bool freshOrderAllowed(std::uint16_t locate) const noexcept;
    bool faulted() const noexcept { return faulted_; }
    std::uint64_t nextSequence() const noexcept { return nextSequence_; }
    const std::optional<std::string>& session() const noexcept { return session_; }
    const ReconstructionBook& book() const noexcept { return book_; }
    std::optional<RecoveryRequest> recoveryRequest() const;
private:
    ReconstructionBook book_;
    std::optional<std::string> session_;
    std::uint64_t nextSequence_{1}, highWater_{1};
    std::optional<std::uint64_t> endSequence_;
    bool faulted_{}, observedData_{};
};

struct FileLimits {
    std::uint64_t maxBytes{64ULL * 1024 * 1024};
    std::uint64_t maxMessages{100000};
    std::size_t maxPayloadBytes{65535};
};
using MessageVisitor = std::function<void(std::uint64_t, const Message&)>;
// File framing: unsigned two-byte big-endian payload length, then ITCH payload.
std::uint64_t readItchFile(const std::filesystem::path& path, const MessageVisitor& visitor,
                           FileLimits limits = {});

} // namespace quant::itch

namespace quant {
// Bounded UI replay (at most 5,000 messages / 64 MiB), throws on any invalid input.
Json replayItchFile(const std::filesystem::path& path);
// Writes an explicitly synthetic, independently authored length-prefixed demo.
void writeItchDemo(const std::filesystem::path& path);
} // namespace quant
