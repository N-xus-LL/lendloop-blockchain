#pragma once

#include <cstdint>
#include <vector>

struct TimingStatistics {
    double meanMicroseconds;
    double medianMicroseconds;
};

[[nodiscard]] TimingStatistics calculateTimingStatistics(const std::vector<std::uint64_t>& samples);
[[nodiscard]] double calculateSpeedup(double sequentialMeanMicroseconds, double comparisonMeanMicroseconds);
[[nodiscard]] double calculateEnergyChangePercent(double sequentialJoules, double comparisonJoules);
[[nodiscard]] std::uint64_t raplCounterDelta(std::uint64_t startMicrojoules,
                                             std::uint64_t endMicrojoules,
                                             std::uint64_t maxRangeMicrojoules);