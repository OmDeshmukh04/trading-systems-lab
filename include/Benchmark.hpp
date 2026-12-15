#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace quant {
void runBenchmark(std::size_t eventCount, std::uint64_t seed, std::uint64_t intervalNs,
                  const std::filesystem::path& directory);
}
