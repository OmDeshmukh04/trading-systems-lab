#pragma once
#include "Json.hpp"
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace quant {
std::string checksum(const std::string& bytes);
Json readJson(const std::filesystem::path& path);
void writeJsonAtomic(const std::filesystem::path& path, const Json& value);
void writeCheckedState(const std::filesystem::path& path, Json value);
Json readCheckedState(const std::filesystem::path& path);

struct JournalRecord { std::uint64_t sequence{}; std::string digest; Json payload; };
struct JournalRead { std::vector<JournalRecord> records; bool truncatedTail{}; };
class JournalWriter {
public:
    explicit JournalWriter(const std::filesystem::path& path, bool append = false);
    ~JournalWriter();
    JournalWriter(const JournalWriter&) = delete;
    JournalWriter& operator=(const JournalWriter&) = delete;
    void append(const Json& payload);
    std::uint64_t count() const { return sequence_; }
    const std::string& digest() const { return previous_; }
private:
    std::FILE* file_{};
    std::uint64_t sequence_{};
    std::string previous_{"0000000000000000"};
};
JournalRead readJournal(const std::filesystem::path& path, bool allowTruncatedTail = false);
}
