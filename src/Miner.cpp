#include "Miner.h"

#include <atomic>
#include <exception>
#include <limits>
#include <stdexcept>
#include <thread>
#include <vector>

Block Miner::mineSequential(const Block& candidate) {
    if (!candidate.validDifficulty()) {
        throw std::invalid_argument("Difficulty must be between 0 and 64");
    }

    Block result = candidate;
    for (result.nonce = 0; ; ++result.nonce) {
        result.hash = result.calculateHash();
        if (result.meetsDifficulty(result.hash)) {
            return result;
        }
        if (result.nonce == std::numeric_limits<std::uint64_t>::max()) {
            throw std::overflow_error("No valid nonce found");
        }
    }
}

Block Miner::mineParallel(const Block& candidate, unsigned int threadCount) {
    if (!candidate.validDifficulty() || threadCount == 0) {
        throw std::invalid_argument("Expected difficulty 0 to 64 and a positive thread count");
    }

    Block result = candidate;
    std::atomic<bool> stop{false};
    std::exception_ptr error;

    auto search = [&](std::uint64_t nonce) {
        try {
            while (!stop.load()) {
                auto hash = candidate.calculateHashForNonce(nonce);
                if (candidate.meetsDifficulty(hash)) {
                    // Only the first worker to change false to true writes the result.
                    if (!stop.exchange(true)) {
                        result.nonce = nonce;
                        result.hash.swap(hash);
                    }
                    return;
                }
                if (nonce > std::numeric_limits<std::uint64_t>::max() - threadCount) {
                    return;
                }
                nonce += threadCount;
            }
        } catch (...) {
            if (!stop.exchange(true)) {
                error = std::current_exception();
            }
        }
    };

    std::vector<std::thread> workers;
    try {
        for (unsigned int i = 0; i < threadCount && !stop.load(); ++i) {
            workers.emplace_back(search, i);
        }
    } catch (...) {
        stop = true;
        for (auto& worker : workers) {
            worker.join();
        }
        throw;
    }
    for (auto& worker : workers) {
        worker.join();
    }
    if (error) {
        std::rethrow_exception(error);
    }
    if (!stop.load()) {
        throw std::overflow_error("No valid nonce found");
    }
    return result;
}
