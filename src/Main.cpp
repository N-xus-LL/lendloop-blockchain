#include <chrono>
#include <cstddef>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include "Blockchain.hpp"
#include "Config.hpp"
#include "MinerFactory.hpp"
#include "Separators.hpp"

int main(int argc, char* argv[]) {
    using namespace std::chrono;
    try {
        const Config cfg = parseConfig(argc, argv);
        const std::uint8_t initialDifficulty = cfg.initialDifficulty;
        const std::size_t blockCount        = cfg.blockCount;
        const std::size_t workerCount       = cfg.workerCount;

        Blockchain chain(initialDifficulty);
        const std::unique_ptr<Miner> miner = MinerFactory::create(cfg.mode, workerCount);
        steady_clock::duration elapsed{};

        std::cout
            << separators::separator_major << '\n'
            << "LOOPCHAIN – CORE" << '\n'
            << separators::separator_minor << '\n'
            << "• Blockchain Input Parameters"
            << ": mode = " << modeToString(cfg.mode)
            << ", initial difficulty = " << static_cast<unsigned int>(initialDifficulty)
            << ", blocks = " << blockCount
            << ", threads = " << workerCount;

        for (std::size_t i = 0; i < blockCount; ++i) {
            const std::int64_t timestamp = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
            const Block candidate = chain.createCandidate("Loan " + std::to_string(i + 1), timestamp);

            const time_point<steady_clock> start = steady_clock::now();
            const Block block = miner->mine(candidate);
            elapsed += steady_clock::now() - start;

            if (!chain.appendBlock(block))
                throw std::runtime_error("Mined block rejected");

            std::cout << std::endl
                << "• Block" << block.index
                << ": data = " << block.data
                << ", hash = " << block.hash
                << ", nonce = " << block.nonce
                << ", difficulty = " << static_cast<unsigned int>(block.difficulty)
                << ", timestamp = " << block.timestamp;
        }

        const bool valid = chain.validateChain();
        std::cout
            << '\n'
            << "• Blockchain Work Summary"
            << ": blocks = " << blockCount
            << ", mining_us = " << duration_cast<microseconds>(elapsed).count()
            << ", valid = " << valid << '\n'
            << separators::separator_major;

        return valid ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n' << usageString();
        return 1;
    }
}
