#pragma once

#include <array>
#include <cstddef>

enum class MeasurementStrategy {
    Sequential,
    Threads,
    Mpi1,
    Mpi2,
    Mpi4,
    Mpi6
};

inline constexpr std::size_t measurementTrialCount = 25;
inline constexpr std::size_t totalMiningWorkers = 12;
inline constexpr std::array<MeasurementStrategy, 6> measurementBaseOrder{
    MeasurementStrategy::Sequential,
    MeasurementStrategy::Threads,
    MeasurementStrategy::Mpi1,
    MeasurementStrategy::Mpi2,
    MeasurementStrategy::Mpi4,
    MeasurementStrategy::Mpi6
};

[[nodiscard]] std::array<MeasurementStrategy, measurementBaseOrder.size()>
measurementOrderForTrial(std::size_t oneBasedTrial);
[[nodiscard]] std::size_t mpiRanksFor(MeasurementStrategy strategy);
[[nodiscard]] std::size_t workersPerRankFor(MeasurementStrategy strategy);
[[nodiscard]] const char* measurementStrategyName(MeasurementStrategy strategy) noexcept;