#include <charconv>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include "Config.hpp"

namespace {

std::uint64_t parseNumber(std::string_view text) {
    std::uint64_t value{};
    const char* end = text.data() + text.size();
    const std::from_chars_result parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        throw std::invalid_argument("Expected a non-negative integer");
    return value;
}

std::size_t parsePositiveSize(std::string_view text) {
    const std::uint64_t value = parseNumber(text);
    if (value == 0 || value > std::numeric_limits<std::size_t>::max())
        throw std::invalid_argument("Expected a positive value within the supported size range");
    return value;
}

Mode parseMode(std::string_view text) {
    if (text == "sequential") return Mode::Sequential;
    if (text == "threads")    return Mode::Threads;
    if (text == "mpi")        return Mode::MPI;
    throw std::invalid_argument("Unknown mode: " + std::string(text));
}

} // namespace

std::string_view modeToString(Mode mode) noexcept {
    switch (mode) {
        case Mode::Sequential: return "sequential";
        case Mode::Threads:    return "threads";
        case Mode::MPI:        return "mpi";
    }
    return "unknown";   // unreachable; satisfies -Wreturn-type
}

const char* usageString() noexcept {
    return
        "Usage: loopchain-core <mode> [difficulty 0..64] [blocks >= 1] [workers >= 1]\n"
        "  modes: sequential | threads | mpi\n"
        "  workers is only valid for threads and mpi modes\n";
}

Config parseConfig(int argc, char* argv[]) {
    Config cfg;

    if (argc > 5) throw std::invalid_argument("Too many arguments");
    if (argc > 1) cfg.mode = parseMode(argv[1]);
    if (argc > 2) {
        const std::uint64_t d = parseNumber(argv[2]);
        if (d > 64) throw std::invalid_argument("Difficulty must be between 0 and 64");
        cfg.initialDifficulty = static_cast<std::uint8_t>(d);
    }
    if (argc > 3) cfg.blockCount = parsePositiveSize(argv[3]);
    if (argc > 4) {
        cfg.workerCount = parsePositiveSize(argv[4]);
        cfg.workerCountExplicit = true;
    }

    // Per-mode rules - this is the only place the grammar differs by mode
    switch (cfg.mode) {
        case Mode::Sequential:
            if (cfg.workerCountExplicit)
                throw std::invalid_argument("Sequential mode takes no worker count");
            cfg.workerCount = 1;
            break;
        case Mode::Threads:
        case Mode::MPI:
            if (!cfg.workerCountExplicit) {
                unsigned hc = std::thread::hardware_concurrency();
                cfg.workerCount = hc > 0 ? hc : 1;
            }
            break;
    }

    return cfg;
}