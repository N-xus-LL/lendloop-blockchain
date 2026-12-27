#include "Blockchain.h"
#include "Miner.h"

#include <charconv>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <thread>

int parseNumber(std::string_view text) {
    int value;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || value < 0) {
        throw std::invalid_argument("Expected a non-negative integer");
    }
    return value;
}

int main(int argc, char* argv[]) {
    using namespace std::chrono;
    try {
        const std::string mode = argc > 1 ? argv[1] : "sequential";
        const int difficulty = argc > 2 ? parseNumber(argv[2]) : 3;
        const int count = argc > 3 ? parseNumber(argv[3]) : 2;
        unsigned int threads = 1;
        if (mode == "threads") {
            threads = std::thread::hardware_concurrency();
            if (threads == 0) {
                threads = 1;
            }
            if (argc > 4) {
                threads = parseNumber(argv[4]);
            }
        }
        if ((mode != "sequential" && mode != "threads") || difficulty > 64 || count == 0
            || threads == 0 || argc > 5 || (mode == "sequential" && argc > 4)) {
            throw std::invalid_argument("Invalid mode, difficulty, block count or thread count");
        }

        Blockchain chain;
        steady_clock::duration elapsed{};
        std::cout << "mode=" << mode << " difficulty=" << difficulty
                  << " blocks=" << count << " threads=" << threads << '\n';
        for (int i = 0; i < count; ++i) {
            const auto timestamp = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
            const auto candidate = chain.createCandidate("Loan " + std::to_string(i + 1), difficulty, timestamp);

            const auto start = steady_clock::now();
            const Block block = mode == "sequential" ? Miner::mineSequential(candidate)
                                                    : Miner::mineParallel(candidate, threads);
            elapsed += steady_clock::now() - start;

            if (!chain.addBlock(block)) {
                throw std::runtime_error("Mined block rejected");
            }
            std::cout << "Block " << block.index << " data=" << block.data
                      << " timestamp=" << block.timestamp << " nonce=" << block.nonce
                      << " hash=" << block.hash << '\n';
        }
        const bool valid = chain.validateChain();
        std::cout << "SUMMARY mode=" << mode << " threads=" << threads << " difficulty=" << difficulty
                  << " blocks=" << count << " mining_us=" << duration_cast<microseconds>(elapsed).count()
                  << " valid=" << valid << '\n';
        return valid ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\nUsage: PPR_projektna [sequential|threads] [difficulty] [blocks] [threads only in threads mode]\n";
        return 1;
    }
}
