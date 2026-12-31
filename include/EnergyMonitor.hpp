#pragma once

// Energy accounting backends have explicit process or package scope.
//
// macOS: proc_pid_rusage(RUSAGE_INFO_V6).ri_energy_nj — cumulative energy
//        (nanojoules) attributed to this process since launch
// Linux: /sys/class/powercap/intel-rapl:0/energy_uj — cumulative package
//        energy (microjoules) since boot, global (not per-process)
//        Requires RAPL access; on most distros root-owned, privileges 0644
//
// Read at begin/end and subtract, so per-window deltas are valid,
// even though the counter is system-wide

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#if defined(__APPLE__)
  #include <libproc.h>
  #include <sys/resource.h>
  #include <unistd.h>
#elif defined(__linux__)
  #include <cstdio>
  #include <cstdlib>
#endif

struct EnergyMetrics {
    std::optional<double> energy_mj;
};

enum class EnergyBackendScope {
    Process,
    Package,
    Unavailable
};

inline EnergyBackendScope energy_backend_scope() {
#if defined(__APPLE__)
    return EnergyBackendScope::Process;
#elif defined(__linux__)
    return EnergyBackendScope::Package;
#else
    return EnergyBackendScope::Unavailable;
#endif
}

inline const char* energy_backend_scope_name() {
#if defined(__APPLE__)
    return "process";
#elif defined(__linux__)
    return "package/system";
#else
    return "unavailable";
#endif
}

inline const char* energy_backend_name() {
#if defined(__APPLE__)
    return "proc_pid_rusage_ri_energy_nj";
#elif defined(__linux__)
    return "linux_rapl_package_energy_uj";
#else
    return "unavailable";
#endif
}

class EnergyMonitor {
public:
    void begin_window(const std::string& name) {
        baselines_[name] = read_energy_nj();
    }

    EnergyMetrics end_window(const std::string& name) {
        EnergyMetrics m;
        auto it = baselines_.find(name);
        if (it == baselines_.end()) return m;

        std::optional<int64_t> now = read_energy_nj();
        std::optional<int64_t> base = it->second;
        baselines_.erase(it);

        if (!now.has_value() || !base.has_value()) return m;

        int64_t delta = *now - *base;
        // Both backends can wrap/reset on overflow; don't report garbage
        if (delta < 0) return m;

        m.energy_mj = static_cast<double>(delta) / 1e6;
        return m;
    }

private:
    std::map<std::string, std::optional<int64_t>> baselines_;

    // Return energy in nanojoules for the current process (macOS) or for
    // the package as a whole (Linux RAPL). The absolute unit is nJ in both
    // cases so end_window() can do a plain subtraction
    inline std::optional<int64_t> read_energy_nj() {
    #if defined(__APPLE__)
        rusage_info_v6 usage{};
        const int rc = proc_pid_rusage(
            getpid(),
            RUSAGE_INFO_V6,
            reinterpret_cast<rusage_info_t*>(&usage)
        );
        if (rc != 0) return std::nullopt;
        return static_cast<int64_t>(usage.ri_energy_nj);
    #elif defined(__linux__)
        // RAPL is in microjoules; convert to nanojoules for a common unit
        FILE* f = std::fopen("/sys/class/powercap/intel-rapl:0/energy_uj", "r");
        if (!f) return std::nullopt;
        unsigned long long uj = 0;
        const int n = std::fscanf(f, "%llu", &uj);
        std::fclose(f);
        if (n != 1) return std::nullopt;
        return static_cast<int64_t>(uj) * 1000LL;
    #else
        return std::nullopt;
    #endif
    }
};