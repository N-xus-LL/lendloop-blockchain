#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <variant>

struct SequentialMiningSettings {
    static constexpr std::string_view name = "sequential";
    [[nodiscard]] static constexpr std::size_t workerCount() noexcept { return 1; }
};

struct ThreadedMiningSettings {
    static constexpr std::string_view name = "threads";
    std::size_t workers = 1;
    [[nodiscard]] constexpr std::size_t workerCount() const noexcept { return workers; }
};

struct MpiMiningSettings {
    static constexpr std::string_view name = "mpi";
    static constexpr std::size_t automaticWorkers = 0;
    std::size_t workers = 1;
    [[nodiscard]] constexpr std::size_t workerCount() const noexcept { return workers; }
};

using MiningStrategy = std::variant<SequentialMiningSettings, ThreadedMiningSettings, MpiMiningSettings>;

struct Config {
    MiningStrategy miningStrategy = MpiMiningSettings{};
    std::uint8_t initialDifficulty = 3;
    std::size_t blockCount = 2;
};

[[nodiscard]] Config parseConfig(std::size_t argc, char* argv[]);
[[nodiscard]] std::string_view miningStrategyName(const MiningStrategy& strategy) noexcept;
[[nodiscard]] std::size_t miningWorkerCount(const MiningStrategy& strategy) noexcept;
[[nodiscard]] std::size_t workersForLocalRank(
    std::size_t logicalCpusOnNode,
    std::size_t ranksOnNode,
    std::size_t localRank
) noexcept;
[[nodiscard]] const char* usageString() noexcept;