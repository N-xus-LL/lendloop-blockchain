#include <atomic>
#include <exception>
#include <stdexcept>
#include <thread>
#include <vector>
#include "Miner.hpp"

MiningResult SequentialMiner::tryMine(const Block& candidate) const {
    if (!candidate.hasValidDifficulty())
        throw std::invalid_argument("Difficulty must be between 0 and 64");

    const auto& r = range();
    Block result = candidate;

    for (std::uint64_t nonce = r.start; ; ) {
        if (nonce > r.limit) return {};     // exhausted, not an error

        result.nonce = nonce;
        result.hash  = candidate.calculateHashForNonce(nonce);

        if (candidate.meetsDifficulty(result.hash)) {
            MiningResult out;
            out.found = true;
            out.nonce = nonce;
            out.block = std::move(result);
            return out;
        }

        if (nonce > r.limit - r.stride) return {};  // next step would overflow
        nonce += r.stride;
    }
}

MiningResult ThreadedMiner::tryMine(const Block& candidate) const {
    if (!candidate.hasValidDifficulty())
        throw std::invalid_argument("Difficulty must be between 0 and 64");

    const auto& r = range();

    std::atomic<bool> stop{false};
    std::exception_ptr error;
    MiningResult result;        // written by the winning thread under `stop.exchange`
    std::mutex resultMutex;     // needed because MiningResult has std::string

    auto search = [&](std::uint64_t nonce) {
        try {
            const std::uint64_t step = static_cast<std::uint64_t>(workerCount) * r.stride;

            while (!stop.load(std::memory_order_relaxed)) {
                if (nonce > r.limit) return;

                auto hash = candidate.calculateHashForNonce(nonce);
                if (candidate.meetsDifficulty(hash)) {
                    if (!stop.exchange(true, std::memory_order_acq_rel)) {
                        std::lock_guard lock(resultMutex);
                        result.found = true;
                        result.nonce = nonce;
                        result.block = candidate;
                        result.block.nonce = nonce;
                        result.block.hash  = std::move(hash);
                    }
                    return;
                }

                if (nonce > r.limit - step) return;
                nonce += step;
            }
        } catch (...) {
            if (!stop.exchange(true, std::memory_order_acq_rel)) {
                std::lock_guard lock(resultMutex);
                error = std::current_exception();
            }
        }
    };

    std::vector<std::thread> workers;
    workers.reserve(workerCount);

    try {
        for (std::size_t i = 0; i < workerCount && !stop.load(); ++i)
            workers.emplace_back(search, r.start + static_cast<std::uint64_t>(i) * r.stride);
    } catch (...) {
        stop = true;
        for (auto& w : workers) w.join();
        throw;
    }

    for (auto& w : workers) w.join();

    if (error) std::rethrow_exception(error);
    return result;  // found=false if nobody hit, caller's problem
}

//// TODO(MPI):
/*
MiningResult MPIMiner::tryMine(const Block& candidate) const {
    ...
}
*/