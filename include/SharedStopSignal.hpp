#pragma once

#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>

class SharedStopSignal final {
public:
    static constexpr std::uint32_t noWinner = std::numeric_limits<std::uint32_t>::max();

    [[nodiscard]] static std::string uniqueName();
    [[nodiscard]] static std::unique_ptr<SharedStopSignal> create(std::string_view name);
    [[nodiscard]] static std::unique_ptr<SharedStopSignal> open(std::string_view name);
    static void unlinkName(std::string_view name);

    ~SharedStopSignal();

    SharedStopSignal(const SharedStopSignal&) = delete;
    SharedStopSignal& operator=(const SharedStopSignal&) = delete;

    void reset() noexcept;
    [[nodiscard]] bool isStopped() const noexcept;
    [[nodiscard]] bool announceProof(std::uint32_t rank) noexcept;
    void requestStop() noexcept;
    [[nodiscard]] std::uint32_t winningRank() const noexcept;

private:
    struct Mapping;
    struct State;

    SharedStopSignal(std::unique_ptr<Mapping> mapping, State* state) noexcept;

    std::unique_ptr<Mapping> mapping_;
    State* state_;
};