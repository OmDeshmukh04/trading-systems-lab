#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace quant {

// Measures a deterministic synthetic MoldUDP64/ITCH replay through book,
// quote-policy, and pre-trade-risk processing. File output is written after timing.
void runFeedStudy(std::size_t events, std::uint64_t seed,
                  const std::filesystem::path& directory);

} // namespace quant
