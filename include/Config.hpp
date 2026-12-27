#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

enum class Mode { Sequential, Threads, MPI };

struct Config {
    Mode         mode                = Mode::Sequential;
    std::uint8_t initialDifficulty   = 3;
    std::size_t  blockCount          = 2;
    std::size_t  workerCount         = 1;
    bool         workerCountExplicit = false;   // distinguishes "threads" (default=hw) from "threads 8"
};

[[nodiscard]] Config parseConfig(int argc, char* argv[]);
[[nodiscard]] std::string_view modeToString(Mode mode) noexcept;
[[nodiscard]] const char* usageString() noexcept;