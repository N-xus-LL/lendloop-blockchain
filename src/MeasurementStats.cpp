#include "MeasurementStats.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace {

double quantile(const std::vector<double>& ordered, const double probability) {
    if (ordered.empty()) throw std::invalid_argument("Cannot calculate quantiles for an empty sample set");
    const double position = probability * static_cast<double>(ordered.size() - 1);
    const std::size_t lower = static_cast<std::size_t>(std::floor(position));
    const std::size_t upper = static_cast<std::size_t>(std::ceil(position));
    const double fraction = position - static_cast<double>(lower);
    return ordered[lower] + (ordered[upper] - ordered[lower]) * fraction;
}

std::map<std::size_t, const TrialMeasurement*> indexByTrial(const std::vector<TrialMeasurement>& measurements) {
    std::map<std::size_t, const TrialMeasurement*> indexed;
    for (const TrialMeasurement& measurement : measurements) {
        if (measurement.runtimeMicroseconds == 0)
            throw std::invalid_argument("Trial runtime must be positive");
        if (!indexed.emplace(measurement.trialId, &measurement).second)
            throw std::invalid_argument("Trial IDs must be unique within a configuration");
    }
    return indexed;
}

} // namespace

TimingStatistics calculateTimingStatistics(const std::vector<std::uint64_t>& samples) {
    if (samples.empty())
        throw std::invalid_argument("Cannot calculate statistics for an empty sample set");

    std::vector<double> ordered(samples.begin(), samples.end());
    std::sort(ordered.begin(), ordered.end());
    return {quantile(ordered, 0.5), quantile(ordered, 0.25), quantile(ordered, 0.75)};
}

DistributionStatistics calculateDistributionStatistics(std::vector<double> samples) {
    if (samples.empty())
        throw std::invalid_argument("Cannot calculate statistics for an empty sample set");
    std::sort(samples.begin(), samples.end());
    return {quantile(samples, 0.5), quantile(samples, 0.25), quantile(samples, 0.75)};
}

std::optional<DistributionStatistics> calculateAvailableStatistics(const std::vector<double>& samples) {
    if (samples.empty()) return std::nullopt;
    return calculateDistributionStatistics(samples);
}

PairedComparisonStatistics calculatePairedComparison(const std::vector<TrialMeasurement>& baseline,
                                                      const std::vector<TrialMeasurement>& comparison) {
    const auto baselineByTrial = indexByTrial(baseline);
    const auto comparisonByTrial = indexByTrial(comparison);
    (void)comparisonByTrial;

    PairedComparisonStatistics result{};
    std::vector<double> speedups;
    std::vector<double> energyChanges;
    for (const TrialMeasurement& comparisonTrial : comparison) {
        const auto baselineTrial = baselineByTrial.find(comparisonTrial.trialId);
        if (baselineTrial == baselineByTrial.end()) continue;

        const double speedup = calculateSpeedup(
            static_cast<double>(baselineTrial->second->runtimeMicroseconds),
            static_cast<double>(comparisonTrial.runtimeMicroseconds));
        std::optional<double> energyChange;
        if (baselineTrial->second->energyJoules && comparisonTrial.energyJoules
            && *baselineTrial->second->energyJoules > 0.0) {
            energyChange = calculateEnergyChangePercent(
                *baselineTrial->second->energyJoules, *comparisonTrial.energyJoules);
            energyChanges.push_back(*energyChange);
            if (*energyChange < 0.0) ++result.lowerEnergyCount;
        }
        result.trials.push_back({comparisonTrial.trialId, speedup, energyChange});
        speedups.push_back(speedup);
        if (speedup > 1.0) ++result.fasterCount;
    }

    result.runtimePairCount = speedups.size();
    result.energyPairCount = energyChanges.size();
    if (speedups.empty())
        throw std::invalid_argument("No matched runtime trials are available for comparison");
    result.speedup = calculateDistributionStatistics(std::move(speedups));
    result.energyChange = calculateAvailableStatistics(energyChanges);
    return result;
}

double calculateSpeedup(const double baselineRuntimeMicroseconds, const double comparisonRuntimeMicroseconds) {
    if (baselineRuntimeMicroseconds <= 0 || comparisonRuntimeMicroseconds <= 0)
        throw std::invalid_argument("Mining times must be positive");
    return baselineRuntimeMicroseconds / comparisonRuntimeMicroseconds;
}

double calculateEnergyChangePercent(const double sequentialJoules, const double comparisonJoules) {
    if (sequentialJoules <= 0 || comparisonJoules < 0)
        throw std::invalid_argument("Sequential energy must be positive and comparison energy non-negative");
    return (comparisonJoules / sequentialJoules - 1.0) * 100.0;
}

std::uint64_t raplCounterDelta(const std::uint64_t startMicrojoules,
                               const std::uint64_t endMicrojoules,
                               const std::uint64_t maxRangeMicrojoules) {
    if (maxRangeMicrojoules == 0 || startMicrojoules >= maxRangeMicrojoules
        || endMicrojoules >= maxRangeMicrojoules)
        throw std::invalid_argument("RAPL counter readings must be inside a positive counter range");
    if (endMicrojoules >= startMicrojoules)
        return endMicrojoules - startMicrojoules;
    return maxRangeMicrojoules - startMicrojoules + endMicrojoules;
}