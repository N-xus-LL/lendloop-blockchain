#pragma once

#include <mpi.h>
#include <optional>
#include <stdexcept>

struct ActiveEnergyTotal {
    bool available = false;
    double joules = 0.0;
};

[[nodiscard]] inline ActiveEnergyTotal sumActiveRankEnergy(
    const std::optional<double> localEnergyJoules,
    const MPI_Comm activeCommunicator
) {
    if (activeCommunicator == MPI_COMM_NULL)
        throw std::invalid_argument("Active energy reduction requires a valid communicator");

    const int localAvailable = localEnergyJoules.has_value() ? 1 : 0;
    int allAvailable = 0;
    if (MPI_Allreduce(&localAvailable, &allAvailable, 1, MPI_INT, MPI_MIN, activeCommunicator) != MPI_SUCCESS)
        throw std::runtime_error("MPI_Allreduce(active energy availability) failed");
    if (allAvailable == 0) return {};

    const double localJoules = *localEnergyJoules;
    double totalJoules = 0.0;
    if (MPI_Allreduce(&localJoules, &totalJoules, 1, MPI_DOUBLE, MPI_SUM, activeCommunicator) != MPI_SUCCESS)
        throw std::runtime_error("MPI_Allreduce(active energy sum) failed");
    return {true, totalJoules};
}