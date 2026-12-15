#include "Itch.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace {
void require(bool condition) {
    if (!condition) std::abort();
}
} // namespace

// Build separately with clang++ -fsanitize=fuzzer,address,undefined, Itch.cpp,
// and the include/nlohmann paths. Feed both .itch fixtures and Mold datagrams.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace quant::itch;
    if (size > 65507) return 0;
    const Bytes bytes(data, size);
    try { (void)decodePayload(bytes); } catch (const ProtocolError&) {}
    try { (void)decodeMoldPacket(bytes); } catch (const ProtocolError&) {}
    MoldItchFeed rawFeed;
    try { rawFeed.ingest(bytes); } catch (const ProtocolError&) { require(!rawFeed.healthy()); }

    ReconstructionBook book;
    MoldItchFeed feed;
    std::size_t offset = 0;
    std::size_t records = 0;
    // Interpret input as bounded length-prefixed payloads and, independently,
    // length-prefixed datagrams to exercise sequences of state transitions.
    while (size - offset >= 2 && records++ < 512) {
        const auto length = static_cast<std::size_t>((static_cast<unsigned>(data[offset]) << 8U) | data[offset + 1]);
        offset += 2;
        if (length > size - offset) break;
        const auto record = bytes.subspan(offset, length);
        offset += length;
        const auto before = book.snapshot();
        const auto directory = book.instruments();
        const auto count = book.messageCount();
        const auto executed = book.executedQuantity();
        try {
            book.apply(decodePayload(record));
            for (const auto& order : book.snapshot()) require(order.order.quantity != 0);
        } catch (const ProtocolError&) {
            require(book.snapshot() == before);
            require(book.instruments() == directory);
            require(book.messageCount() == count);
            require(book.executedQuantity() == executed);
        }
        try { feed.ingest(record); }
        catch (const ProtocolError&) { require(!feed.healthy()); }
    }
    return 0;
}

#ifdef QUANT_ITCH_FUZZ_STANDALONE
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

// Portable deterministic corpus smoke test when libFuzzer is unavailable.
int main(int argc, char** argv) {
    std::size_t cases = 0;
    for (int argument = 1; argument < argc; ++argument) {
        std::ifstream input(argv[argument], std::ios::binary);
        if (!input) return 2;
        const std::vector<std::uint8_t> original(std::istreambuf_iterator<char>(input), {});
        LLVMFuzzerTestOneInput(original.data(), original.size());
        ++cases;
        for (std::size_t i = 0; i < original.size(); ++i) {
            LLVMFuzzerTestOneInput(original.data(), i);
            ++cases;
            for (unsigned bit = 0; bit < 8; ++bit) {
                auto mutated = original;
                mutated[i] ^= static_cast<std::uint8_t>(1U << bit);
                LLVMFuzzerTestOneInput(mutated.data(), mutated.size());
                ++cases;
            }
        }
    }
    std::cout << cases << " deterministic fuzz smoke inputs completed\n";
}
#endif
