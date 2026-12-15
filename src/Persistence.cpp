#include "Persistence.hpp"
#include "StateCodec.hpp"
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#include <fcntl.h>
#endif

namespace quant {
namespace {
std::FILE* openBinary(const std::filesystem::path& path, bool append = false) {
#ifdef _WIN32
    auto* file = _wfopen(path.c_str(),append ? L"ab" : L"wb");
#else
    auto* file = std::fopen(path.c_str(),append ? "ab" : "wb");
#endif
    if (!file) throw std::runtime_error("cannot open output: " + path.string());
    return file;
}
void sync(std::FILE* file) {
    if (std::fflush(file) != 0) throw std::runtime_error("file flush failed");
#ifdef _WIN32
    if (_commit(_fileno(file)) != 0) throw std::runtime_error("file commit failed");
#else
    if (::fsync(fileno(file)) != 0) throw std::runtime_error("file fsync failed");
#endif
}
void write(std::FILE* file, const std::string& bytes) {
    if (std::fwrite(bytes.data(),1,bytes.size(),file) != bytes.size()) throw std::runtime_error("file write failed");
    sync(file);
}
void boundedFile(const std::filesystem::path& path) {
    if (std::filesystem::file_size(path) > 256ULL * 1024 * 1024) throw std::invalid_argument("input exceeds 256 MiB");
}
}

std::string checksum(const std::string& bytes) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char byte : bytes) { hash ^= byte; hash *= 1099511628211ULL; }
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << hash;
    return out.str();
}

Json readJson(const std::filesystem::path& path) {
    boundedFile(path);
    std::ifstream in(path,std::ios::binary);
    if (!in) throw std::runtime_error("cannot open JSON: " + path.string());
    return Json::parse(in);
}

void writeJsonAtomic(const std::filesystem::path& path, const Json& value) {
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());
    auto temporary = path;
    temporary += ".pending";
    auto* file = openBinary(temporary);
    try { write(file,value.dump(2) + "\n"); }
    catch (...) { std::fclose(file); throw; }
    if (std::fclose(file) != 0) throw std::runtime_error("file close failed");
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::system_error(static_cast<int>(GetLastError()),std::system_category(),"atomic file replacement");
#else
    std::filesystem::rename(temporary,path);
    const auto parent = path.parent_path().empty() ? std::filesystem::path(".") : path.parent_path();
    const int directory = ::open(parent.c_str(),O_RDONLY | O_DIRECTORY);
    if (directory < 0) throw std::runtime_error("cannot open parent directory for fsync");
    const int result = ::fsync(directory);
    ::close(directory);
    if (result != 0) throw std::runtime_error("directory fsync failed");
#endif
}

void writeCheckedState(const std::filesystem::path& path, Json value) {
    value.erase("checksum");
    value["checksum"] = checksum(value.dump());
    writeJsonAtomic(path,value);
}
Json readCheckedState(const std::filesystem::path& path) {
    auto value = readJson(path);
    const auto expected = value.at("checksum").get<std::string>();
    value.erase("checksum");
    if (checksum(value.dump()) != expected) throw std::invalid_argument("state checksum mismatch");
    if (value.at("schema_version") != 1) throw std::invalid_argument("unsupported state schema");
    return value;
}

JournalWriter::JournalWriter(const std::filesystem::path& path, bool append) {
    if (append) {
        const auto existing = readJournal(path);
        sequence_ = existing.records.size();
        if (!existing.records.empty()) previous_ = existing.records.back().digest;
    }
    file_ = openBinary(path,append);
}
JournalWriter::~JournalWriter() { if (file_) std::fclose(file_); }
void JournalWriter::append(const Json& payload) {
    Json entry{{"schema_version",1},{"sequence",sequence_+1},{"previous",previous_},{"payload",payload}};
    const auto digest = checksum(entry.dump());
    entry["checksum"] = digest;
    write(file_,entry.dump() + "\n");
    ++sequence_;
    previous_ = digest;
}

JournalRead readJournal(const std::filesystem::path& path, bool allowTruncatedTail) {
    boundedFile(path);
    std::ifstream in(path,std::ios::binary);
    if (!in) throw std::runtime_error("cannot open journal");
    JournalRead result;
    std::string previous = "0000000000000000", line;
    std::uint64_t sequence = 0;
    while (std::getline(in,line)) {
        if (in.eof()) {
            if (!allowTruncatedTail) throw std::invalid_argument("truncated journal tail");
            result.truncatedTail = true;
            break;
        }
        if (line.size() > 8 * 1024 * 1024) throw std::invalid_argument("journal record too large");
        auto value = Json::parse(line);
        const auto digest = value.at("checksum").get<std::string>();
        value.erase("checksum");
        if (checksum(value.dump()) != digest || value.at("previous") != previous)
            throw std::invalid_argument("journal checksum chain mismatch");
        if (value.at("schema_version") != 1 || unsignedField(value,"sequence") != ++sequence)
            throw std::invalid_argument("journal sequence or schema mismatch");
        result.records.push_back({sequence,digest,value.at("payload")});
        previous = digest;
    }
    if (in.bad()) throw std::runtime_error("journal read failure");
    return result;
}
}
