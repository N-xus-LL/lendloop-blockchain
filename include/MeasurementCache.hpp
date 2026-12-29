#pragma once

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

struct MeasurementCacheConfig {
    std::string mode;
    std::size_t repetitions = 0;
    std::size_t mpiRanks = 0;
    std::size_t workers = 0;
    std::string energySource;
    std::size_t energyParticipants = 0;
    std::uint8_t fixedDifficulty = 0;
    std::size_t fixedBlocks = 1;
    std::uint8_t adaptiveInitialDifficulty = 0;
    std::size_t adaptiveBlocks = 0;
};

struct MeasurementRecord {
    std::string scenario;
    std::size_t trial = 0;
    std::string mode;
    std::size_t orderPosition = 0;
    std::size_t energyParticipants = 0;
    std::uint64_t miningMicroseconds = 0;
    std::optional<double> energyJoules;
    std::vector<std::uint8_t> difficulties;
};

[[nodiscard]] std::string measurementCacheFilename(const MeasurementCacheConfig& config);
void writeMeasurementCacheHeader(std::ostream& output);
void writeMeasurementCacheRecord(std::ostream& output,
                                 const MeasurementCacheConfig& config,
                                 const MeasurementRecord& record);
[[nodiscard]] std::optional<std::vector<MeasurementRecord>> readMeasurementCache(
    std::istream& input,
    const MeasurementCacheConfig& config,
    const std::vector<std::string>& expectedModes,
    std::string& error);