#include <algorithm>
#include <charconv>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include "Config.hpp"

namespace {

std::uint64_t parseNumber(std::string_view text) {
    std::uint64_t value{};
    const char* end = text.data() + text.size();
    const std::from_chars_result parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        throw std::invalid_argument("Expected a non-negative integer");
    return value;
}

std::size_t parsePositiveSize(std::string_view text) {
    const std::uint64_t value = parseNumber(text);
    if (value == 0 || value > std::numeric_limits<std::size_t>::max())
        throw std::invalid_argument("Expected a positive value within the supported size range");
    return value;
}

void validateStrategyName(std::string_view text) {
    if (text == "sequential" || text == "threads" || text == "mpi") return;
    throw std::invalid_argument("Unknown mode: " + std::string(text));
}

} // namespace

std::string_view miningStrategyName(const MiningStrategy& strategy) noexcept {
    return std::visit([](const auto& settings) { return settings.name; }, strategy);
}

std::size_t miningWorkerCount(const MiningStrategy& strategy) noexcept {
    return std::visit([](const auto& settings) { return settings.workerCount(); }, strategy);
}

std::size_t workersForLocalRank(
    const std::size_t logicalCpusOnNode,
    const std::size_t ranksOnNode,
    const std::size_t localRank
) noexcept {
    if (ranksOnNode == 0 || localRank >= ranksOnNode) return 1;

    const std::size_t cpus = std::max<std::size_t>(1, logicalCpusOnNode);
    const std::size_t baseWorkers = cpus / ranksOnNode;
    const std::size_t extraWorkers = localRank < cpus % ranksOnNode ? 1 : 0;
    return std::max<std::size_t>(1, baseWorkers + extraWorkers);
}

const char* usageString() noexcept {
    return
        "Usage: loopchain-core <mode> [difficulty 0..64] [blocks >= 1] [workers >= 1]\n"
        "  modes: sequential | threads | mpi\n"
        "  workers is only valid for threads and mpi modes\n";
}

Config parseConfig(const std::size_t argc, char* argv[]) {
    Config cfg;

    if (argc > 5) throw std::invalid_argument("Too many arguments");
    const std::string_view strategyName = argc > 1 ? argv[1] : "sequential";
    validateStrategyName(strategyName);
    if (argc > 2) {
        const std::uint64_t d = parseNumber(argv[2]);
        if (d > 64) throw std::invalid_argument("Difficulty must be between 0 and 64");
        cfg.initialDifficulty = static_cast<std::uint8_t>(d);
    }
    if (argc > 3) cfg.blockCount = parsePositiveSize(argv[3]);

    const bool workerCountExplicit = argc > 4;
    const std::size_t workerCount = workerCountExplicit ? parsePositiveSize(argv[4]) : 0;
    if (strategyName == "sequential") {
        if (workerCountExplicit)
            throw std::invalid_argument("Sequential mode takes no worker count");
        cfg.miningStrategy = SequentialMiningSettings{};
    } else if (strategyName == "threads") {
        const std::size_t hardwareConcurrency =
            static_cast<std::size_t>(std::thread::hardware_concurrency());
        const std::size_t defaultWorkerCount =
            hardwareConcurrency != 0 ? hardwareConcurrency : std::size_t{1};
        const std::size_t selectedWorkerCount = workerCountExplicit ? workerCount : defaultWorkerCount;
        cfg.miningStrategy = ThreadedMiningSettings{selectedWorkerCount};
    } else {
        const std::size_t selectedWorkerCount = workerCountExplicit
            ? workerCount : MpiMiningSettings::automaticWorkers;
        cfg.miningStrategy = MpiMiningSettings{selectedWorkerCount};
    }

    return cfg;
}