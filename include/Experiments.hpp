#pragma once

#include "PooledOrderBook.hpp"
#include "Workload.hpp"
#include <filesystem>

namespace quant {

enum class CommunicationVariant { SingleThread, MutexQueue, ReaderWriterQueue };

struct CommunicationConfig {
    std::size_t capacity{256};
    std::uint64_t arrivalIntervalNs{};
    // Test-only deterministic saturation: release consumer after the first full admission.
    bool prefillBeforeConsumer{};
};

struct ExperimentSample {
    std::uint64_t scheduledNs{}, startNs{}, finishNs{};
    std::size_t backpressureAttempts{};
};

struct ExperimentRun {
    std::vector<ExperimentSample> samples;
    std::vector<EventOutcome> outcomes;
    std::vector<Order> finalState;
    std::uint64_t tradedQuantity{}, elapsedNs{};
    std::size_t serviced{}, rejected{}, unaffected{}, backpressureEvents{}, backpressureAttempts{}, maxDepth{};
    std::size_t queueStorageCapacity{};
    std::optional<PoolResources> resources;
    std::optional<PoolResources> initialResources;
};

// Returns raw results; the caller must compare all outcomes and final state to an oracle.
ExperimentRun runCommunicationWorkload(const std::vector<InputEvent>& inputs,
                                      CommunicationVariant variant,
                                      CommunicationConfig config = {});

// Requires 1..2000000 events, 5..100 repetitions and a directory without experiments.json.
void runExperiments(std::size_t count, std::uint64_t seed, std::size_t repetitions,
                    const std::filesystem::path& directory);

}  // namespace quant
