#include <iostream>
#include <string>
#include <string_view>
#include <vector>
#include "SharedStopSignal.hpp"

#ifdef _WIN32
#include <process.h>
#else
#include <cerrno>
#include <cstring>
#include <unistd.h>
#endif

#ifndef LOOPCHAIN_MPIEXEC_PATH
#define LOOPCHAIN_MPIEXEC_PATH "mpiexec"
#endif

#ifndef LOOPCHAIN_MPIEXEC_NUMPROC_FLAG
#define LOOPCHAIN_MPIEXEC_NUMPROC_FLAG "-n"
#endif

#ifndef LOOPCHAIN_MPIEXEC_PREFLAGS
#define LOOPCHAIN_MPIEXEC_PREFLAGS ""
#endif

#ifndef LOOPCHAIN_MPIEXEC_POSTFLAGS
#define LOOPCHAIN_MPIEXEC_POSTFLAGS ""
#endif

#ifndef LOOPCHAIN_BENCHMARK_PATH
#define LOOPCHAIN_BENCHMARK_PATH "loopchain-benchmark"
#endif

#ifndef LOOPCHAIN_BENCHMARK_PILOT
#define LOOPCHAIN_BENCHMARK_PILOT 0
#endif

namespace {
void appendFlags(std::vector<std::string>& arguments, const std::string& flags) {
    std::size_t start = 0;
    while (start < flags.size()) {
        const auto end = flags.find('|', start);
        const auto length = end == std::string::npos ? std::string::npos : end - start;
        const auto flag = flags.substr(start, length);
        if (!flag.empty()) arguments.push_back(flag);
        if (end == std::string::npos) break;
        start = end + 1;
    }
}
}

int runBenchmark(int argc, char* argv[]);

int main(int argc, char* argv[]) {
    constexpr std::string_view workerArgument = "--loopchain-benchmark-worker";
    if (argc > 1 && argv[1] == workerArgument)
        return runBenchmark(argc - 1, argv + 1);

    std::vector<std::string> arguments{LOOPCHAIN_MPIEXEC_PATH};
    if constexpr (*LOOPCHAIN_MPIEXEC_NUMPROC_FLAG != '\0')
        arguments.emplace_back(LOOPCHAIN_MPIEXEC_NUMPROC_FLAG);
    arguments.emplace_back("6");
    appendFlags(arguments, LOOPCHAIN_MPIEXEC_PREFLAGS);
    arguments.emplace_back(LOOPCHAIN_BENCHMARK_PATH);
    appendFlags(arguments, LOOPCHAIN_MPIEXEC_POSTFLAGS);
    arguments.emplace_back(workerArgument);
    arguments.emplace_back("--loopchain-stop-shm");
    arguments.emplace_back(SharedStopSignal::uniqueName());
#if LOOPCHAIN_BENCHMARK_PILOT
    arguments.emplace_back("--pilot");
#endif
    for (int i = 1; i < argc; ++i) arguments.emplace_back(argv[i]);

    std::vector<char*> childArguments;
    childArguments.reserve(arguments.size() + 1);
    for (auto& argument : arguments) childArguments.push_back(argument.data());
    childArguments.push_back(nullptr);

#ifdef _WIN32
    const auto status = _spawnv(_P_WAIT, LOOPCHAIN_MPIEXEC_PATH, childArguments.data());
    if (status == -1) {
        std::cerr << "[ERROR] Could not start MPI launcher '" << LOOPCHAIN_MPIEXEC_PATH
                  << "': " << errno << '\n';
        return 1;
    }
    return static_cast<int>(status);
#else
    execvp(LOOPCHAIN_MPIEXEC_PATH, childArguments.data());
    std::cerr << "[ERROR] Could not start MPI launcher '" << LOOPCHAIN_MPIEXEC_PATH
              << "': " << std::strerror(errno) << '\n';
    return 1;
#endif
}