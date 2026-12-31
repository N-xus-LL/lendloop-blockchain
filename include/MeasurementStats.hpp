#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

struct TimingStatistics {
    double medianMicroseconds;
    double firstQuartileMicroseconds;
    double thirdQuartileMicroseconds;
};

struct DistributionStatistics {
    double median;
    double firstQuartile;
    double thirdQuartile;
};

struct TrialMeasurement {
    std::size_t trialId;
    std::uint64_t runtimeMicroseconds;
    std::optional<double> energyJoules;
};

struct PairedTrialRatios {
    std::size_t trialId;
    double speedup;
    std::optional<double> energyChangePercent;
};

struct PairedComparisonStatistics {
    std::vector<PairedTrialRatios> trials;
    DistributionStatistics speedup;
    std::optional<DistributionStatistics> energyChange;
    std::size_t fasterCount;
    std::size_t runtimePairCount;
    std::size_t lowerEnergyCount;
    std::size_t energyPairCount;
};

[[nodiscard]] TimingStatistics calculateTimingStatistics(const std::vector<std::uint64_t>& samples);
[[nodiscard]] DistributionStatistics calculateDistributionStatistics(std::vector<double> samples);
[[nodiscard]] std::optional<DistributionStatistics> calculateAvailableStatistics(
    const std::vector<double>& samples);
[[nodiscard]] PairedComparisonStatistics calculatePairedComparison(
    const std::vector<TrialMeasurement>& baseline,
    const std::vector<TrialMeasurement>& comparison);
[[nodiscard]] double calculateSpeedup(double baselineRuntimeMicroseconds, double comparisonRuntimeMicroseconds);
[[nodiscard]] double calculateEnergyChangePercent(double sequentialJoules, double comparisonJoules);
[[nodiscard]] std::uint64_t raplCounterDelta(std::uint64_t startMicrojoules,
                                             std::uint64_t endMicrojoules,
                                             std::uint64_t maxRangeMicrojoules);