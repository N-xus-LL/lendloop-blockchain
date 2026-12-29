#include "MeasurementCache.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <exception>
#include <iomanip>
#include <set>
#include <sstream>
#include <string_view>
#include <tuple>
#include <utility>

namespace {

constexpr std::string_view header =
    "scenario,trial,requested_mode,mode,order_position,run_energy_participants,energy_source,energy_participants,mpi_ranks,workers,trials_per_scenario,"
    "fixed_difficulty,fixed_blocks,adaptive_initial_difficulty,adaptive_blocks,actual_difficulties,mining_us,energy_j";

std::string safeToken(const std::string& value) {
    std::string token;
    token.reserve(value.size());
    for (const unsigned char character : value) {
        if ((character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
            || (character >= '0' && character <= '9') || character == '-') {
            token.push_back(static_cast<char>(character));
        } else if (token.empty() || token.back() != '_') {
            token.push_back('_');
        }
    }
    while (!token.empty() && token.back() == '_') token.pop_back();
    return token.empty() ? "unknown" : token;
}

template <typename Integer>
bool parseInteger(const std::string& value, Integer& parsed) {
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    return error == std::errc{} && end == value.data() + value.size();
}

std::vector<std::string> splitFields(const std::string& line) {
    std::vector<std::string> fields;
    std::istringstream input(line);
    std::string field;
    while (std::getline(input, field, ',')) fields.push_back(field);
    if (!line.empty() && line.back() == ',') fields.emplace_back();
    return fields;
}

bool matchesConfig(const std::vector<std::string>& fields, const MeasurementCacheConfig& config) {
    return fields[2] == config.mode
        && fields[6] == config.energySource
        && fields[7] == std::to_string(config.energyParticipants)
        && fields[8] == std::to_string(config.mpiRanks)
        && fields[9] == std::to_string(config.workers)
        && fields[10] == std::to_string(config.repetitions)
        && fields[11] == std::to_string(static_cast<unsigned int>(config.fixedDifficulty))
        && fields[12] == std::to_string(config.fixedBlocks)
        && fields[13] == std::to_string(static_cast<unsigned int>(config.adaptiveInitialDifficulty))
        && fields[14] == std::to_string(config.adaptiveBlocks);
}

bool parseDifficulties(const std::string& value, std::vector<std::uint8_t>& difficulties) {
    std::istringstream input(value);
    std::string field;
    while (std::getline(input, field, ';')) {
        unsigned int difficulty = 0;
        if (!parseInteger(field, difficulty) || difficulty > 64) return false;
        difficulties.push_back(static_cast<std::uint8_t>(difficulty));
    }
    return !difficulties.empty();
}

std::string expectedModeAt(const std::vector<std::string>& modes,
                           const std::size_t trial,
                           const std::size_t orderPosition) {
    if (modes.size() == 2) {
        const std::size_t positionInCycle = (trial - 1) % 4;
        const bool reversed = positionInCycle == 1 || positionInCycle == 2;
        return modes[reversed ? modes.size() - orderPosition : orderPosition - 1];
    }
    return modes[((trial - 1) + orderPosition - 1) % modes.size()];
}

} // namespace

std::string measurementCacheFilename(const MeasurementCacheConfig& config) {
    std::ostringstream filename;
    filename << "measurements-cache/trials_" << config.repetitions
             << "-mpiRanks_" << config.mpiRanks
             << "-mode_" << safeToken(config.mode)
             << "-workers_" << config.workers
             << "-fixed-difficulty_" << static_cast<unsigned int>(config.fixedDifficulty)
             << "-blocks_" << config.fixedBlocks
             << "-adaptive-initialDifficulty_" << static_cast<unsigned int>(config.adaptiveInitialDifficulty)
             << "-blocks_" << config.adaptiveBlocks
             << "-energySource_" << safeToken(config.energySource)
             << "-energyParticipants_" << config.energyParticipants << ".csv";
    return filename.str();
}

void writeMeasurementCacheHeader(std::ostream& output) {
    output << header << '\n';
}

void writeMeasurementCacheRecord(std::ostream& output,
                                 const MeasurementCacheConfig& config,
                                 const MeasurementRecord& record) {
    output << record.scenario << ',' << record.trial << ',' << config.mode << ',' << record.mode << ','
           << record.orderPosition << ',' << record.energyParticipants << ',' << config.energySource << ','
           << config.energyParticipants << ',' << config.mpiRanks << ','
           << config.workers << ',' << config.repetitions << ','
           << static_cast<unsigned int>(config.fixedDifficulty) << ',' << config.fixedBlocks << ','
           << static_cast<unsigned int>(config.adaptiveInitialDifficulty) << ',' << config.adaptiveBlocks << ',';
    for (std::size_t index = 0; index < record.difficulties.size(); ++index) {
        if (index != 0) output << ';';
        output << static_cast<unsigned int>(record.difficulties[index]);
    }
    output << ',' << record.miningMicroseconds << ',';
    if (record.energyJoules) output << std::setprecision(17) << *record.energyJoules;
    else output << "[MISSING]";
    output << '\n';
    output.flush();
}

std::optional<std::vector<MeasurementRecord>> readMeasurementCache(
    std::istream& input,
    const MeasurementCacheConfig& config,
    const std::vector<std::string>& expectedModes,
    std::string& error) {
    std::string line;
    if (!std::getline(input, line) || line != header) {
        error = "cache header is missing or has an unsupported format";
        return std::nullopt;
    }

    std::vector<MeasurementRecord> records;
    std::set<std::tuple<std::string, std::size_t, std::string>> seenRecords;
    std::set<std::tuple<std::string, std::size_t, std::size_t>> seenPositions;
    while (std::getline(input, line)) {
        if (line.empty()) continue;
        const std::vector<std::string> fields = splitFields(line);
        if (fields.size() != 18 || !matchesConfig(fields, config)) {
            error = "cache row is malformed or its input parameters do not match";
            return std::nullopt;
        }

        MeasurementRecord record;
        record.scenario = fields[0];
        record.mode = fields[3];
        std::uint64_t trial = 0;
        std::uint64_t orderPosition = 0;
        std::uint64_t energyParticipants = 0;
        if (!parseInteger(fields[1], trial) || trial == 0 || trial > config.repetitions
            || !parseInteger(fields[4], orderPosition) || orderPosition == 0
            || orderPosition > expectedModes.size()
            || !parseInteger(fields[5], energyParticipants)
            || !parseInteger(fields[16], record.miningMicroseconds)
            || record.miningMicroseconds == 0
            || (record.scenario != "fixed" && record.scenario != "adaptive")
            || std::find(expectedModes.begin(), expectedModes.end(), record.mode) == expectedModes.end()) {
            error = "cache row contains an invalid trial, scenario, mode, or runtime";
            return std::nullopt;
        }
        record.trial = static_cast<std::size_t>(trial);
        record.orderPosition = static_cast<std::size_t>(orderPosition);
        if (record.mode != expectedModeAt(expectedModes, record.trial, record.orderPosition)) {
            error = "cache row does not match the recorded counterbalanced mode order";
            return std::nullopt;
        }
        const std::size_t expectedParticipants = config.energySource == "disabled" ? 0
            : record.mode == "mpi" ? config.energyParticipants : 1;
        if (energyParticipants != expectedParticipants) {
            error = "cache row has an unexpected energy participant count";
            return std::nullopt;
        }
        record.energyParticipants = static_cast<std::size_t>(energyParticipants);

        const std::size_t expectedBlocks = record.scenario == "fixed" ? config.fixedBlocks : config.adaptiveBlocks;
        if (!parseDifficulties(fields[15], record.difficulties) || record.difficulties.size() != expectedBlocks) {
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
            const std::size_t initialBlockCount = std::min(config.adaptiveBlocks, std::size_t{10});
            if (std::any_of(record.difficulties.begin(), record.difficulties.begin() + initialBlockCount,
                            [&](const std::uint8_t value) { return value != config.adaptiveInitialDifficulty; })) {
                error = "adaptive-scenario cache row has an unexpected initial difficulty";
                return std::nullopt;
            }
        }

        if (config.energySource == "disabled" && fields[17] != "[MISSING]") {
            error = "energy-disabled cache rows must mark energy as missing";
            return std::nullopt;
        }
        if (fields[17] != "[MISSING]") {
            try {
                std::size_t consumed = 0;
                const double energy = std::stod(fields[17], &consumed);
                if (consumed != fields[17].size() || !std::isfinite(energy) || energy < 0.0) {
                    error = "cache row contains an invalid energy value";
                    return std::nullopt;
                }
                record.energyJoules = energy;
            } catch (const std::exception&) {
                error = "cache row contains an invalid energy value";
                return std::nullopt;
            }
        }

        const auto recordKey = std::make_tuple(record.scenario, record.trial, record.mode);
        const auto positionKey = std::make_tuple(record.scenario, record.trial, record.orderPosition);
        if (!seenRecords.insert(recordKey).second || !seenPositions.insert(positionKey).second) {
            error = "cache contains duplicate trial records or order positions";
            return std::nullopt;
        }
        records.push_back(std::move(record));
    }

    const std::size_t expectedRecordCount = config.repetitions * expectedModes.size() * 2;
    if (records.size() != expectedRecordCount) {
        error = "cache is incomplete";
        return std::nullopt;
    }
    for (const std::string_view scenario : {"fixed", "adaptive"}) {
        for (std::size_t trial = 1; trial <= config.repetitions; ++trial) {
            for (const std::string& mode : expectedModes) {
                if (!seenRecords.contains(std::make_tuple(std::string(scenario), trial, mode))) {
                    error = "cache is missing one or more trial records";
                    return std::nullopt;
                }
            }
            for (std::size_t orderPosition = 1; orderPosition <= expectedModes.size(); ++orderPosition) {
                if (!seenPositions.contains(std::make_tuple(std::string(scenario), trial, orderPosition))) {
                    error = "cache is missing one or more trial order positions";
                    return std::nullopt;
                }
            }
        }
    }
    return records;
}