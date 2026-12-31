#include "MeasurementCache.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <openssl/evp.h>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#endif

namespace {

constexpr std::string_view csvHeader =
    "scenario,trial,strategy,mpi_ranks,order_position,energy_participants,runtime_us,energy_j,actual_difficulties";
constexpr std::string_view manifestDigestPrefix = "# manifest_sha256=";

using ManifestParameters = std::map<std::string, std::string>;

std::string sha256Hex(const std::string_view value) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digestLength = 0;
    if (EVP_Digest(value.data(), value.size(), digest.data(), &digestLength, EVP_sha256(), nullptr) != 1)
        throw std::runtime_error("Unable to calculate SHA-256 cache identity");
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (unsigned int index = 0; index < digestLength; ++index)
        output << std::setw(2) << static_cast<unsigned int>(digest[index]);
    return output.str();
}

std::string joinNumbers(const std::vector<std::size_t>& values) {
    std::ostringstream output;
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (index != 0) output << ',';
        output << values[index];
    }
    return output.str();
}

std::string joinStrings(const std::vector<std::string>& values) {
    std::ostringstream output;
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (index != 0) output << ',';
        output << values[index];
    }
    return output.str();
}

ManifestParameters manifestParameters(const MeasurementCacheConfig& config) {
    ManifestParameters values{
        {"adaptive_blocks", std::to_string(config.adaptiveBlocks)},
        {"adaptive_initial_difficulty", std::to_string(static_cast<unsigned int>(config.adaptiveInitialDifficulty))},
        {"adaptive_retarget_every", std::to_string(config.adaptiveRetargetEvery)},
        {"base_order", joinStrings(config.baseOrder)},
        {"completion_semantics", config.completionSemantics},
        {"energy_scope", config.energyScope},
        {"energy_source", config.energySource},
        {"fixed_blocks", std::to_string(config.fixedBlocks)},
        {"fixed_difficulty", std::to_string(static_cast<unsigned int>(config.fixedDifficulty))},
        {"mpi_ranks", joinNumbers(config.mpiRanks)},
        {"schedule", config.schedule},
        {"schema", std::to_string(config.schemaVersion)},
        {"timing_semantics", config.timingSemantics},
        {"total_workers", std::to_string(config.totalWorkers)},
        {"trial_count", std::to_string(config.trialCount)},
        {"worker_policy", config.workerPolicy}
    };
    for (const auto& [strategy, participants] : config.energyParticipants)
        values.emplace("energy_participants." + strategy, std::to_string(participants));
    return values;
}

std::string manifestText(const ManifestParameters& values) {
    std::ostringstream output;
    for (const auto& [key, value] : values) output << key << '=' << value << '\n';
    return output.str();
}

template <typename Integer>
bool parseInteger(const std::string& value, Integer& parsed) {
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    return error == std::errc{} && end == value.data() + value.size();
}

std::vector<std::string> splitFields(const std::string& line, const char delimiter) {
    std::vector<std::string> fields;
    std::istringstream input(line);
    std::string field;
    while (std::getline(input, field, delimiter)) fields.push_back(field);
    if (!line.empty() && line.back() == delimiter) fields.emplace_back();
    return fields;
}

bool parseDifficulties(const std::string& value, std::vector<std::uint8_t>& difficulties) {
    for (const std::string& field : splitFields(value, ';')) {
        unsigned int difficulty = 0;
        if (!parseInteger(field, difficulty) || difficulty > 64) return false;
        difficulties.push_back(static_cast<std::uint8_t>(difficulty));
    }
    return !difficulties.empty();
}

std::optional<std::size_t> expectedMpiRanks(const MeasurementCacheConfig& config,
                                            const std::string& strategy) {
    if (strategy == "sequential" || strategy == "threads") return 0;
    if (!strategy.starts_with("mpi-")) return std::nullopt;
    std::size_t ranks = 0;
    if (!parseInteger(strategy.substr(4), ranks)
        || std::find(config.mpiRanks.begin(), config.mpiRanks.end(), ranks) == config.mpiRanks.end())
        return std::nullopt;
    return ranks;
}

std::optional<std::size_t> expectedEnergyParticipants(const MeasurementCacheConfig& config,
                                                      const std::string& strategy) {
    const auto found = config.energyParticipants.find(strategy);
    if (found == config.energyParticipants.end()) return std::nullopt;
    return found->second;
}

std::string expectedStrategyAt(const MeasurementCacheConfig& config,
                               const std::size_t trial,
                               const std::size_t orderPosition) {
    const std::size_t offset = (trial - 1) % config.baseOrder.size();
    return config.baseOrder[(offset + orderPosition - 1) % config.baseOrder.size()];
}

std::string parameterMismatch(const ManifestParameters& stored, const ManifestParameters& expected) {
    auto storedValue = stored.begin();
    auto expectedValue = expected.begin();
    while (storedValue != stored.end() || expectedValue != expected.end()) {
        if (expectedValue == expected.end()
            || (storedValue != stored.end() && storedValue->first < expectedValue->first))
            return "unexpected manifest parameter '" + storedValue->first + "'";
        if (storedValue == stored.end() || expectedValue->first < storedValue->first)
            return "missing manifest parameter '" + expectedValue->first + "'";
        if (storedValue->second != expectedValue->second)
            return "manifest parameter '" + storedValue->first + "' differs";
        ++storedValue;
        ++expectedValue;
    }
    return "manifest parameters differ";
}

bool filenameMatchesIdentity(const std::string_view filename, const std::string& fullIdentity) {
    const std::string basename = std::filesystem::path(filename).filename().string();
    const std::string hash12 = fullIdentity.substr(0, 12);
    return basename == hash12 + ".csv" || basename == hash12 + ".staging.csv";
}

bool validateManifest(std::istream& input, const MeasurementCacheConfig& config,
                      const std::string_view filename, std::string& csvHeaderLine, std::string& error) {
    std::string line;
    if (!std::getline(input, line) || !line.starts_with(manifestDigestPrefix)) {
        error = "cache manifest digest is missing or is not the first line";
        return false;
    }
    const std::string storedDigest = line.substr(manifestDigestPrefix.size());
    if (storedDigest.size() != 64) {
        error = "cache manifest digest is malformed";
        return false;
    }

    ManifestParameters storedParameters;
    std::string canonicalStored;
    std::string priorKey;
    bool foundCsvHeader = false;
    while (std::getline(input, line)) {
        if (!line.starts_with('#')) {
            csvHeaderLine = line;
            foundCsvHeader = true;
            break;
        }
        std::string parameter = line.substr(1);
        if (parameter.starts_with(' ')) parameter.erase(0, 1);
        const std::size_t separator = parameter.find('=');
        if (separator == std::string::npos || separator == 0) {
            error = "cache manifest contains a malformed parameter line";
            return false;
        }
        const std::string key = parameter.substr(0, separator);
        const std::string value = parameter.substr(separator + 1);
        if ((!priorKey.empty() && key <= priorKey) || !storedParameters.emplace(key, value).second) {
            error = "cache manifest parameters are not uniquely sorted";
            return false;
        }
        priorKey = key;
        canonicalStored += key + '=' + value + '\n';
    }
    if (!foundCsvHeader) {
        error = "cache CSV header is missing after its manifest";
        return false;
    }
    if (sha256Hex(canonicalStored) != storedDigest) {
        error = "cache manifest digest does not match its parameters";
        return false;
    }

    const ManifestParameters expectedParameters = manifestParameters(config);
    if (storedParameters != expectedParameters) {
        error = parameterMismatch(storedParameters, expectedParameters);
        return false;
    }
    if (sha256Hex(manifestText(expectedParameters)) != storedDigest) {
        error = "cache manifest does not match the current benchmark parameter hash";
        return false;
    }
    if (!filenameMatchesIdentity(filename, sha256Hex(manifestText(expectedParameters)))) {
        error = "cache filename does not match the current parameter hash";
        return false;
    }
    if (csvHeaderLine != csvHeader) {
        error = "cache CSV header is unsupported or truncated";
        return false;
    }
    return true;
}

} // namespace

std::string canonicalMeasurementManifest(const MeasurementCacheConfig& config) {
    return manifestText(manifestParameters(config));
}

std::string measurementManifestSha256(const MeasurementCacheConfig& config) {
    return sha256Hex(canonicalMeasurementManifest(config));
}

std::string measurementCacheIdentity(const MeasurementCacheConfig& config) {
    return measurementManifestSha256(config);
}

std::string measurementCacheFilename(const MeasurementCacheConfig& config) {
    return "measurements-cache/" + measurementCacheIdentity(config).substr(0, 12) + ".csv";
}

std::string measurementCacheStagingFilename(const MeasurementCacheConfig& config) {
    return "measurements-cache/" + measurementCacheIdentity(config).substr(0, 12) + ".staging.csv";
}

void writeMeasurementCacheHeader(std::ostream& output, const MeasurementCacheConfig& config) {
    const std::string canonical = canonicalMeasurementManifest(config);
    output << manifestDigestPrefix << sha256Hex(canonical) << '\n';
    std::istringstream parameters(canonical);
    std::string line;
    while (std::getline(parameters, line)) output << "# " << line << '\n';
    output << csvHeader << '\n';
}

void writeMeasurementCacheRecord(std::ostream& output, const MeasurementRecord& record) {
    output << record.scenario << ',' << record.trial << ',' << record.strategy << ',' << record.mpiRanks << ','
           << record.orderPosition << ',' << record.energyParticipants << ',' << record.miningMicroseconds << ',';
    if (record.energyJoules) {
        std::ostringstream energy;
        energy << std::setprecision(17) << *record.energyJoules;
        output << energy.str();
    } else {
        output << "[MISSING]";
    }
    output << ',';
    for (std::size_t index = 0; index < record.difficulties.size(); ++index) {
        if (index != 0) output << ';';
        output << static_cast<unsigned int>(record.difficulties[index]);
    }
    output << '\n';
    output.flush();
}

std::optional<MeasurementCacheData> readMeasurementCache(std::istream& input,
                                                         const MeasurementCacheConfig& config,
                                                         const std::string_view filename,
                                                         std::string& error) {
    std::string contents{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    if (!contents.empty() && contents.back() != '\n') {
        const std::size_t lastCompleteLine = contents.rfind('\n');
        if (lastCompleteLine == std::string::npos) {
            error = "cache manifest or header is truncated";
            return std::nullopt;
        }
        contents.resize(lastCompleteLine + 1);
    }
    std::istringstream completeLines(contents);
    std::string headerLine;
    if (!validateManifest(completeLines, config, filename, headerLine, error)) return std::nullopt;

    MeasurementCacheData data;
    std::set<std::tuple<std::string, std::size_t, std::string, std::size_t>> seenRecords;
    std::set<std::tuple<std::string, std::size_t, std::size_t>> seenPositions;
    std::string line;
    while (std::getline(completeLines, line)) {
        if (line.empty()) continue;
        const std::vector<std::string> fields = splitFields(line, ',');
        if (fields.size() != 9) {
            error = "cache row is malformed";
            return std::nullopt;
        }

        MeasurementRecord record;
        record.scenario = fields[0];
        record.strategy = fields[2];
        std::uint64_t trial = 0;
        std::uint64_t mpiRanks = 0;
        std::uint64_t orderPosition = 0;
        std::uint64_t energyParticipants = 0;
        if (!parseInteger(fields[1], trial) || trial == 0 || trial > config.trialCount
            || !parseInteger(fields[3], mpiRanks) || !parseInteger(fields[4], orderPosition)
            || orderPosition == 0 || orderPosition > config.baseOrder.size()
            || !parseInteger(fields[5], energyParticipants)
            || !parseInteger(fields[6], record.miningMicroseconds) || record.miningMicroseconds == 0
            || (record.scenario != "fixed" && record.scenario != "adaptive")) {
            error = "cache row contains an invalid trial, scenario, or runtime";
            return std::nullopt;
        }
        const auto strategyPosition = std::find(config.baseOrder.begin(), config.baseOrder.end(), record.strategy);
        const auto expectedRanks = expectedMpiRanks(config, record.strategy);
        const auto expectedParticipants = expectedEnergyParticipants(config, record.strategy);
        if (strategyPosition == config.baseOrder.end() || !expectedRanks || !expectedParticipants
            || mpiRanks != *expectedRanks || energyParticipants != *expectedParticipants
            || record.strategy != expectedStrategyAt(config, static_cast<std::size_t>(trial),
                                                       static_cast<std::size_t>(orderPosition))) {
            error = "cache row strategy, rank count, energy participants, or schedule position is invalid";
            return std::nullopt;
        }
        record.trial = static_cast<std::size_t>(trial);
        record.mpiRanks = static_cast<std::size_t>(mpiRanks);
        record.orderPosition = static_cast<std::size_t>(orderPosition);
        record.energyParticipants = static_cast<std::size_t>(energyParticipants);

        const std::size_t expectedBlocks = record.scenario == "fixed" ? config.fixedBlocks : config.adaptiveBlocks;
        if (!parseDifficulties(fields[8], record.difficulties) || record.difficulties.size() != expectedBlocks) {
            error = "cache row has missing or invalid block difficulty data";
            return std::nullopt;
        }
        if (record.scenario == "fixed"
            && std::any_of(record.difficulties.begin(), record.difficulties.end(), [&](const std::uint8_t value) {
                   return value != config.fixedDifficulty;
               })) {
            error = "fixed-scenario cache row contains a non-fixed difficulty";
            return std::nullopt;
        }
        if (record.scenario == "adaptive") {
            const std::size_t initialBlockCount = std::min(config.adaptiveBlocks, config.adaptiveRetargetEvery);
            if (std::any_of(record.difficulties.begin(), record.difficulties.begin() + initialBlockCount,
                            [&](const std::uint8_t value) { return value != config.adaptiveInitialDifficulty; })) {
                error = "adaptive-scenario cache row has an unexpected initial difficulty";
                return std::nullopt;
            }
        }

        if (fields[7] != "[MISSING]") {
            if (record.energyParticipants == 0
                || (record.strategy.starts_with("mpi-")
                    && config.energySource == "linux_rapl_package_energy_uj")) {
                error = "cache row contains energy outside its configured measurement scope";
                return std::nullopt;
            }
            try {
                std::size_t consumed = 0;
                const double energy = std::stod(fields[7], &consumed);
                if (consumed != fields[7].size() || !std::isfinite(energy) || energy < 0.0) {
                    error = "cache row contains an invalid energy value";
                    return std::nullopt;
                }
                record.energyJoules = energy;
            } catch (const std::exception&) {
                error = "cache row contains an invalid energy value";
                return std::nullopt;
            }
        }

        const auto recordKey = std::make_tuple(record.scenario, record.trial, record.strategy, record.mpiRanks);
        const auto positionKey = std::make_tuple(record.scenario, record.trial, record.orderPosition);
        if (!seenRecords.insert(recordKey).second || !seenPositions.insert(positionKey).second) {
            error = "cache contains duplicate trial records or order positions";
            return std::nullopt;
        }
        data.records.push_back(std::move(record));
    }

    const std::size_t expectedRecordCount = config.trialCount * config.baseOrder.size() * 2;
    if (data.records.size() > expectedRecordCount) {
        error = "cache contains more rows than the configured campaign";
        return std::nullopt;
    }
    if (data.records.empty()) {
        data.state = MeasurementCacheState::Fresh;
        return data;
    }
    for (const std::string_view scenario : {"fixed", "adaptive"}) {
        for (std::size_t trial = 1; trial <= config.trialCount; ++trial) {
            for (std::size_t position = 1; position <= config.baseOrder.size(); ++position) {
                const std::string strategy = expectedStrategyAt(config, trial, position);
                const std::size_t ranks = expectedMpiRanks(config, strategy).value();
                if (!seenRecords.contains(std::make_tuple(std::string(scenario), trial, strategy, ranks))) {
                    data.state = MeasurementCacheState::Partial;
                    return data;
                }
            }
        }
    }
    data.state = MeasurementCacheState::Complete;
    return data;
}

bool removeMeasurementCacheStage(const std::string& stagingPath, std::string& error) {
    std::error_code fileError;
    std::filesystem::remove(stagingPath, fileError);
    if (fileError) {
        error = "could not remove matching staging cache: " + fileError.message();
        return false;
    }
    return true;
}

bool repairMeasurementCacheStageTail(const std::string& stagingPath, std::string& error) {
    std::ifstream input(stagingPath, std::ios::binary);
    if (!input) {
        error = "could not open staging cache to repair its trailing record";
        return false;
    }
    std::string contents{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    if (contents.empty() || contents.back() == '\n') return true;
    const std::size_t lastCompleteLine = contents.rfind('\n');
    if (lastCompleteLine == std::string::npos) {
        error = "staging cache has no complete manifest/header line";
        return false;
    }
    std::error_code resizeError;
    std::filesystem::resize_file(stagingPath, lastCompleteLine + 1, resizeError);
    if (resizeError) {
        error = "could not truncate incomplete staging row: " + resizeError.message();
        return false;
    }
    return true;
}

bool commitMeasurementCacheStage(const std::string& stagingPath,
                                 const std::string& finalPath,
                                 std::string& error) {
    const std::filesystem::path staging(stagingPath);
    const std::filesystem::path final(finalPath);
    if (staging.parent_path().lexically_normal() != final.parent_path().lexically_normal()) {
        error = "staging and final caches must be in the same directory for atomic commit";
        return false;
    }
    if (!std::filesystem::exists(staging)) {
        error = "staging cache does not exist";
        return false;
    }
#if defined(_WIN32)
    if (!MoveFileExW(staging.c_str(), final.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = "atomic staging-cache replacement failed";
        return false;
    }
#else
    std::error_code renameError;
    std::filesystem::rename(staging, final, renameError);
    if (renameError) {
        error = "atomic staging-cache replacement failed: " + renameError.message();
        return false;
    }
#endif
    return true;
}