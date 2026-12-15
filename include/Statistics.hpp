#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace quant {
struct LatencyStats { std::uint64_t p50, p95, p99, p999, maximum; };
inline LatencyStats latencyStats(std::vector<std::uint64_t> values) {
    if (values.empty()) throw std::invalid_argument("cannot summarize empty samples");
    std::sort(values.begin(), values.end());
    const auto percentile = [&](double q) {
        const auto rank = static_cast<std::size_t>(std::ceil(q * static_cast<double>(values.size())));
        return values.at(std::max<std::size_t>(rank, 1) - 1);
    };
    return {percentile(0.50), percentile(0.95), percentile(0.99), percentile(0.999), values.back()};
}
}
