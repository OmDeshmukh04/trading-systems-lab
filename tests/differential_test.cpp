#include "ReferenceBook.hpp"
#include "Workload.hpp"
#include <gtest/gtest.h>

TEST(Differential, SeededMixedWorkloads) {
    for (std::uint64_t seed = 0; seed < 64; ++seed) {
        quant::OrderBook candidate;
        quant::ReferenceBook reference;
        const auto inputs = quant::makeWorkload(4096, seed, true);
        for (std::size_t index = 0; index < inputs.size(); ++index) {
            SCOPED_TRACE("seed=" + std::to_string(seed) + " event=" + std::to_string(index));
            const auto actual = quant::applyEvent(candidate, inputs[index]);
            const auto expected = quant::applyEvent(reference, inputs[index]);
            ASSERT_EQ(actual, expected);
            ASSERT_EQ(candidate.snapshot(), reference.snapshot());
            ASSERT_EQ(candidate.totalTradedQuantity(), reference.totalTradedQuantity());
            ASSERT_FALSE(candidate.invariantViolation());
        }
    }
}

TEST(Differential, WorkloadIsRepeatableAndSeedChangesIt) {
    EXPECT_EQ(quant::makeWorkload(1000, 42, true), quant::makeWorkload(1000, 42, true));
    EXPECT_NE(quant::makeWorkload(1000, 42, true), quant::makeWorkload(1000, 43, true));
}
