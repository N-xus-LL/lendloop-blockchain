#include <chrono>
#include <cstddef>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include "Blockchain.hpp"
#include "Config.hpp"
#include "MinerFactory.hpp"

int main(int argc, char* argv[]) {
    using namespace std::chrono;
    try {
        const Config cfg = parseConfig(argc, argv);
        const auto initialDifficulty = cfg.initialDifficulty;
        const auto blockCount        = cfg.blockCount;
        const auto workerCount       = cfg.workerCount;

        Blockchain chain(initialDifficulty);
        const std::unique_ptr<Miner> miner = MinerFactory::create(cfg.mode, workerCount);

        steady_clock::duration elapsed{};
        std::cout << "• Blockchain (mode = " << modeToString(cfg.mode)
                  << ", initial difficulty = " << static_cast<unsigned int>(initialDifficulty)
                  << ", blocks = " << blockCount
                  << ", threads = " << workerCount << ")\n";

        for (std::size_t i = 0; i < blockCount; ++i) {
            const auto timestamp = static_cast<std::int64_t>(
                duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
            const auto candidate = chain.createCandidate("Loan " + std::to_string(i + 1), timestamp);

            const auto start = steady_clock::now();
            const Block block = miner->mine(candidate);
            elapsed += steady_clock::now() - start;

            if (!chain.appendBlock(block))
                throw std::runtime_error("Mined block rejected");

            std::cout << "• Block " << block.index << " (...)\n";
        }

        const bool valid = chain.validateChain();
        std::cout << "• Blockchain Summary"
                  << " mode=" << modeToString(cfg.mode)
                  << " threads=" << workerCount
                  << " initial_difficulty=" << static_cast<unsigned int>(initialDifficulty)
                  << " difficulty=" << static_cast<unsigned int>(chain.tip().difficulty)
                  << " blocks=" << blockCount
                  << " mining_us=" << duration_cast<microseconds>(elapsed).count()
                  << " valid=" << valid << '\n';

        return valid ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n' << usageString();
        return 1;
    }
}
