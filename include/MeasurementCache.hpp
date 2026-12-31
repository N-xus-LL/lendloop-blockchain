#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct MeasurementCacheConfig {
    std::size_t schemaVersion = 2;
    std::size_t trialCount = 25;
    std::size_t totalWorkers = 12;
    std::vector<std::size_t> mpiRanks{1, 2, 4, 6};
    std::string workerPolicy = "total_evenly_divided_across_active_mpi_ranks";
    std::string schedule = "cyclic_latin_square";
    std::vector<std::string> baseOrder{"sequential", "threads", "mpi-1", "mpi-2", "mpi-4", "mpi-6"};
    std::string timingSemantics = "per_block_mining_only_steady_clock_local_mpi_wtime_rank0_sum";
    std::string completionSemantics = "first_proof_sets_shared_stop_then_active_ranks_join_sync_and_select_first_proof";
    std::string energySource;
    std::string energyScope = "sum of active-rank process energies (coordinator + workers per rank); comparable to Sequential/Threads full-process";
    std::map<std::string, std::size_t> energyParticipants{
        {"sequential", 1}, {"threads", 1}, {"mpi-1", 1}, {"mpi-2", 2}, {"mpi-4", 4}, {"mpi-6", 6}
    };
    std::uint8_t fixedDifficulty = 0;
    std::size_t fixedBlocks = 5;
    std::uint8_t adaptiveInitialDifficulty = 0;
    std::size_t adaptiveBlocks = 11;
    std::size_t adaptiveRetargetEvery = 10;
};

struct MeasurementRecord {
    std::string scenario;
    std::size_t trial = 0;
    std::string strategy;
    std::size_t mpiRanks = 0;
    std::size_t orderPosition = 0;
    std::size_t energyParticipants = 0;
    std::uint64_t miningMicroseconds = 0;
    std::optional<double> energyJoules;
    std::vector<std::uint8_t> difficulties;
};

enum class MeasurementCacheState {
    Fresh,
    Partial,
    Complete
};

struct MeasurementCacheData {
    MeasurementCacheState state = MeasurementCacheState::Fresh;
    std::vector<MeasurementRecord> records;
};

[[nodiscard]] std::string measurementCacheFilename(const MeasurementCacheConfig& config);
[[nodiscard]] std::string measurementCacheStagingFilename(const MeasurementCacheConfig& config);
[[nodiscard]] std::string measurementCacheIdentity(const MeasurementCacheConfig& config);
[[nodiscard]] std::string canonicalMeasurementManifest(const MeasurementCacheConfig& config);
[[nodiscard]] std::string measurementManifestSha256(const MeasurementCacheConfig& config);
void writeMeasurementCacheHeader(std::ostream& output, const MeasurementCacheConfig& config);
void writeMeasurementCacheRecord(std::ostream& output,
                                 const MeasurementRecord& record);
[[nodiscard]] std::optional<MeasurementCacheData> readMeasurementCache(
    std::istream& input,
    const MeasurementCacheConfig& config,
    std::string_view filename,
    std::string& error);
[[nodiscard]] bool removeMeasurementCacheStage(const std::string& stagingPath, std::string& error);
[[nodiscard]] bool repairMeasurementCacheStageTail(const std::string& stagingPath, std::string& error);
[[nodiscard]] bool commitMeasurementCacheStage(const std::string& stagingPath,
                                              const std::string& finalPath,
                                              std::string& error);