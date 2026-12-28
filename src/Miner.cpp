#include <atomic>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>
#include "Miner.hpp"

MiningResult SequentialMiner::tryMine(const Block& candidate) const {
    if (!candidate.hasValidDifficulty())
        throw std::invalid_argument("Difficulty must be between 0 and 64");

    const NonceRange& r = range();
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

        if (r.stride > r.limit - nonce) return {};  // next step would exceed the range
        nonce += r.stride;
    }
}

MiningResult ThreadedMiner::tryMine(const Block& candidate) const {
    if (!candidate.hasValidDifficulty())
        throw std::invalid_argument("Difficulty must be between 0 and 64");

    const NonceRange& r = range();

    std::atomic<bool> stop{false};
    std::exception_ptr error;
    MiningResult result;        // written by the winning thread under `stop.exchange`
    std::mutex resultMutex;     // needed because MiningResult has std::string

    auto search = [&](std::uint64_t nonce) -> void {
        try {
            while (!stop.load(std::memory_order_relaxed)) {
                if (nonce > r.limit) return;

                std::string hash = candidate.calculateHashForNonce(nonce);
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

                const std::uint64_t remaining = r.limit - nonce;
                if (std::cmp_greater(workerCount_, remaining / r.stride)) return;

                const std::uint64_t step = static_cast<std::uint64_t>(workerCount_) * r.stride;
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

    try {
        std::uint64_t nonce = r.start;
        for (std::size_t i = 0; i < workerCount_ && !stop.load(); ++i) {
            if (nonce > r.limit) break;

            workers.emplace_back(search, nonce);

            if (r.stride > r.limit - nonce) break;
            nonce += r.stride;
        }
    } catch (...) {
        stop = true;
        for (std::thread& w : workers) w.join();
        throw;
    }

    for (std::thread& w : workers) w.join();

    if (error) std::rethrow_exception(error);
    return result;  // found=false if nobody hit, caller's problem
}

//// TODO(MPI):
/*
MiningResult MPIMiner::tryMine(const Block& candidate) const {
    ...
}
*/