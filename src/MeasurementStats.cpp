#include "MeasurementStats.hpp"

#include <algorithm>
#include <numeric>
#include <stdexcept>

TimingStatistics calculateTimingStatistics(const std::vector<std::uint64_t>& samples) {
    if (samples.empty())
        throw std::invalid_argument("Cannot calculate statistics for an empty sample set");

    const double mean = std::accumulate(samples.begin(), samples.end(), 0.0) / samples.size();
    std::vector<std::uint64_t> ordered = samples;
    std::sort(ordered.begin(), ordered.end());
    const std::size_t middle = ordered.size() / 2;
    const double median = ordered.size() % 2 == 0
        ? (static_cast<double>(ordered[middle - 1]) + ordered[middle]) / 2.0
        : static_cast<double>(ordered[middle]);
    return {mean, median};
}

double calculateSpeedup(const double sequentialMeanMicroseconds, const double comparisonMeanMicroseconds) {
    if (sequentialMeanMicroseconds <= 0 || comparisonMeanMicroseconds <= 0)
        throw std::invalid_argument("Mining times must be positive");
    return sequentialMeanMicroseconds / comparisonMeanMicroseconds;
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