<hr>

# LoopChain

A C++26 program that records sample lending events in a blockchain and mines blocks using SHA-256 Proof-of-Work. Run it sequentially, with multiple local threads, or across MPI processes that each use multiple threads.

Each run starts with the same genesis block and keeps the chain in memory until the program exits. The examples use generated events such as `Loan 1` and `Loan 2`; no backend or database is required for runs.

<hr>

## Getting Started

### Requirements:
- `CMake` 4.4.2+
- `C++26` compiler with thread support
- `OpenSSL` development files for `libcrypto`
- An MPI-3-capable implementation (such as Open MPI or MPICH)

Run the following commands from the project root:

### Linux

On Ubuntu or Debian, install the build tools and OpenSSL headers.

```sh
sudo apt install build-essential cmake libssl-dev openmpi-bin libopenmpi-dev
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
./build-release/loopchain-core sequential 3 2
./build-release/loopchain-core threads 3 2 4
mpirun -np 2 ./build-release/loopchain-core mpi 3 2 4
```

### Windows (CLion & MinGW)

If you already have a compatible OpenSSL installation, set `OPENSSL_ROOT_DIR` in your CMake profile if CMake cannot find it. Otherwise, use PowerShell to extract the MSYS2 x64 MinGW package into the Git-ignored `.deps/` directory. CMake detects this location automatically. You must also install an MPI implementation that is compatible with your selected Windows compiler and make it discoverable by CMake.

```powershell
New-Item -ItemType Directory -Force .deps
curl.exe -fLsS https://repo.msys2.org/mingw/mingw64/mingw-w64-x86_64-openssl-3.6.5-1-any.pkg.tar.zst -o .deps/openssl.tar.zst
tar -xf .deps/openssl.tar.zst -C .deps mingw64/include mingw64/lib/libcrypto.a mingw64/lib/libssl.a
```

Open the project root in CLion and reload CMake. Select the Release profile and run `LoopChain-Core`. Under **Run → Edit Configurations**, set **Program arguments** to `threads 3 2 4` to mine two blocks with four workers.

### macOS

Install the Xcode Command Line Tools if they are not already available, then install CMake and OpenSSL with [Homebrew](https://brew.sh):

```sh
xcode-select --install
brew install cmake openssl@3 open-mpi
cmake -S . -B build-release \
  -DCMAKE_BUILD_TYPE=Release \
  -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)"
cmake --build build-release
./build-release/loopchain-core sequential 3 2
./build-release/loopchain-core threads 3 2 4
ctest --test-dir build-release --output-on-failure
```

<hr>

## Command-Line Usage

```text
loopchain-core sequential [difficulty] [blocks]
loopchain-core threads [difficulty] [blocks] [workers]
mpirun -np <processes> loopchain-core mpi [difficulty] [blocks] [workers]
```

With no arguments, the program mines two blocks sequentially at difficulty 3.

| Argument | Meaning | Default |
| --- | --- | --- |
| `difficulty` | Initial required leading hexadecimal zeroes in the hash, from 0 to 64 | 3 |
| `blocks` | Number of new blocks after genesis, at least 1 | 2 |
| `workers` | Positive thread count per process for `threads` or `mpi` mode | Threads: hardware concurrency (or 1 if unknown); MPI: node logical CPUs divided among local MPI ranks |

When `workers` is omitted in MPI mode, each process uses `MPI_Comm_split_type` to determine how many MPI ranks share its node, then divides the node's reported logical CPU count among those ranks (assigning any remainder to the first local ranks and using at least one worker per rank). Pass the final `workers` argument to override this automatic per-rank count; for example, `mpirun -np 2 ./build-release/loopchain-core mpi 3 2 4` requests four workers in each MPI process. The automatic count uses `std::thread::hardware_concurrency()`, so scheduler CPU limits or MPI binding may require an explicit worker count.

The regular `mpi` CLI uses `MPI_COMM_WORLD` and partitions nonce search across its ranks, so an MPI runtime can launch it across multiple hosts when each host has a compatible executable and MPI environment. This multi-host capability has not been exercised by the project's local runs. In the regular CLI, each rank searches until it finds its own proof (or exhausts its nonce range) before the ranks coordinate proof selection; a proof on one rank does not immediately stop the others. The benchmark uses a separate shared-memory stop signal and is restricted to ranks on one host.

Start with difficulty 3 or 4. Each additional zero multiplies the expected number of attempts by 16, so high values can make a run impractical. The difficulty adjusts after each 10 mined blocks using a 10-second target interval. It rises by 1 when the measured window is strictly less than half the expected time, falls by 1 when it is strictly more than twice the expected time, and otherwise stays the same. Difficulty is kept between 0 and 64.

The program prints each mined block and a final summary. For example, a successful run might end with:

```text
• Blockchain Summary mode=threads threads=4 initial_difficulty=3 difficulty=3 blocks=2 mining_us=2479 valid=1
```

`valid = 1` means the entire chain passed validation. `mining_us` measures total time in microseconds spent mining, including thread startup and joining. It excludes validation and printing. Runs can use different timestamps and find different nonces, so individual timings are unsuitable for measuring speedup.

<hr>

## Tests

Run the test executables directly in CLion or use CTest. The MPI test is configured as a bounded six-rank launch and exercises subgroups of 1, 2, 4, and 6 ranks.

```sh
ctest --test-dir build-release --output-on-failure
```

CTest runs the regular, measurement, and six-rank MPI suites. Coverage includes worker allocation and schedule rotation, interpolated median/IQR, trial-ID pairing under shuffled records, energy-scope behavior, manifest integrity and resume classification, atomic cache replacement, subgroup communicator membership, idle-rank release, candidate broadcast, and nonce-range exhaustion. The MPI test executable requires six ranks when run directly.

Tests are enabled by default. Configure with `-DBUILD_TESTING=OFF` to skip building them. The MPI integration test has a 120-second CTest timeout.

<hr>

## Performance and Energy Measurements

`LoopChain-Benchmark` is a standalone six-rank MPI benchmark launcher. Click Run on this target to start its campaign; no terminal command is needed. The executable also contains its MPI worker implementation, so there is no separate benchmark worker target. It compares `Sequential`, `Threads`, and MPI-1/2/4/6, recording exactly 25 trials for fixed difficulty 5 with 5 blocks and adaptive initial difficulty 5 with 11 blocks (the 10-block retarget interval is crossed). The campaign does not run a pilot or restart at difficulty 8. `LoopChain-Benchmark-Pilot` is the separate pilot-only launcher.

In CLion, select either the `LoopChain-Benchmark` or `LoopChain-Benchmark-Pilot` executable target and click Run. Each executable launches six copies of itself with the MPI configuration detected by CMake and forwards program arguments to the benchmark; the normal launcher enters the campaign directly, while the pilot launcher adds `--pilot` and exits without entering the campaign. For a short smoke test, set **Program arguments** to `--low-load --no-energy` on the pilot launcher; it exits without writing cache data.

Build and launch the benchmark from a terminal as follows:

```sh
cmake --build build-release --target LoopChain-Benchmark LoopChain-Benchmark-Pilot
./build-release/loopchain-benchmark
```

The `LoopChain-Benchmark` executable starts itself with exactly six MPI ranks, using the MPI configuration detected by CMake. It can be selected and run directly in CLion or invoked as a normal executable.

To run only the unrecorded pilot and exit before cache/campaign processing, pass `--pilot`. This works even if a complete cache exists. `--no-energy` can be added to skip sensor sampling:

```sh
./build-release/loopchain-benchmark --pilot
./build-release/loopchain-benchmark --pilot --no-energy
./build-release/loopchain-benchmark --pilot --low-load --no-energy
```

For a gentler smoke check, `--low-load` (only valid with `--pilot`) keeps all six configurations and MPI subgroup handshakes but mines one block at difficulty 3 with one worker per active rank (Threads uses one worker; MPI-6 uses six total). It writes no cache and is **not comparable** to campaign results. It greatly reduces the amount of work, though the CPU still runs briefly. The standalone launcher accepts the same option:

```sh
./build-release/loopchain-benchmark-pilot --low-load --no-energy
```

Build the standalone pilot launcher executable, then run it directly or select the `LoopChain-Benchmark-Pilot` executable target in the IDE. It starts six copies of itself under the configured MPI launcher, adds `--pilot`, and forwards optional flags such as `--low-load` and `--no-energy`:

```sh
cmake --build build-release --target LoopChain-Benchmark-Pilot
./build-release/loopchain-benchmark-pilot
./build-release/loopchain-benchmark-pilot --no-energy
```

The normal benchmark launch proceeds directly to the campaign. Pilot workloads run only when `--pilot` is explicitly supplied.

Each recorded trial uses the cyclic order `Sequential, Threads, MPI-1, MPI-2, MPI-4, MPI-6`, rotating the first configuration by one position on every trial. A five-second cooldown follows each completed six-configuration trial set. Threads uses exactly 12 mining workers; MPI-k activates the first k world ranks and assigns 12/k workers per rank (12, 6, 3, or 2), with no extra mining thread. Each block is timed separately using a monotonic wall clock: `steady_clock` for Sequential/Threads and rank-0 `MPI_Wtime()` for MPI. Worker creation and the six-rank alignment barrier are outside the timed interval; immediately after rank 0 takes `t0`, it releases its own pool and signals the other active MPI ranks to release theirs. That small MPI start handoff is inside elapsed time; block runtimes are summed for the scenario. Sensor reads, proof selection, chain updates, output, and cache operations are outside the mining window. A TTY-only spinner may appear after the window and its ending energy sample; it is disabled for redirected output and tests.

Results use median and linearly interpolated IQR, not means. Comparisons are paired by original trial ID and include `Threads / Sequential`, each `MPI-k / Sequential`, and `MPI-6 / MPI-1` (distribution gain at a fixed 12-worker total). Per-trial speedups, percentage energy deltas, paired medians, faster/lower-energy counts, and the separate available-energy denominators are printed. No timing-equivalence assertion is made between Threads and MPI-1; the measured decompositions are reported as observed.

MPI workers do not call MPI. All ranks map one run-scoped named shared-memory state containing a lock-free atomic stop flag and winning rank; the first proof-finding worker publishes its rank and stops every active rank's local worker pool. Each rank joins its local threads, then the MPI coordinator synchronizes and broadcasts that first proof. This uses `MPI_THREAD_FUNNELED` and requires all six benchmark ranks to be on the same shared-memory host; it avoids waiting for every rank to finish an independent search. For MPI energy, each active rank samples its process-scoped energy delta over the mining window. The benchmark first uses `MPI_Allreduce(MIN)` to require every active reading, then sums readings with `MPI_Allreduce(SUM)` on the active subgroup communicator; idle ranks are excluded. The total includes each active process's coordinator and workers, making it comparable to Sequential/Threads full-process energy. macOS uses the process-scoped `proc_pid_rusage_ri_energy_nj` backend without `sudo`. Linux RAPL exposes package/system energy rather than per-process energy, so MPI energy is `[MISSING]` there instead of treating package energy as process energy. Unavailable deltas are always `[MISSING]`; energy is never inferred from runtime. `--no-energy` disables sampling.

The cache is keyed by SHA-256 of a canonical sorted parameter manifest; final files are `<hash12>.csv` and in-progress files are `<hash12>.staging.csv` under the project-root `measurements-cache/` directory, regardless of the executable's working directory. The CSV stores raw `runtime_us` and `energy_j` measurements alongside trial and strategy metadata. The manifest includes workload, worker policy, MPI rank set, schedule, timing/completion semantics, energy source and scope, and per-strategy energy participants (`sequential=1`, `threads=1`, `mpi-k=k`; all zero with `--no-energy`). These scope and participant changes produce a new cache identity, so prior MPI energy records are not reused. By default, a compatible staging file is preferred and missing `(scenario, trial, strategy, mpi_ranks)` rows are resumed; if no staging file exists, a compatible complete final cache is reused. Rows are flushed as they complete, so an interrupted campaign leaves resumable staging data. Pass `--recompute` to discard only the matching staging file and start over; the prior final cache remains untouched until a complete staging file validates and is atomically renamed. A mismatched or damaged manifest is rejected with an error and requires `--recompute`.

Generate plots from completed cache files with the included Python script (requires `matplotlib`); it scans `measurements-cache/` by default and writes plots to `results/graphs/`:

```sh
python3 results/plot_measurements.py
```

<hr>

## How It Works

The CLI in [src/Main.cpp](src/Main.cpp) and the [tests](tests/TestsCore.cpp) are built from the same core implementation sources. Public headers use the `.hpp` extension and are in [include/](include/).

- [Block](src/Block.cpp) calculates a 64-character lowercase hexadecimal digest. The input is `index + data + timestamp + previousHash + difficulty + nonce`, concatenated without separators. Numbers use decimal text and timestamps use Unix seconds.
- [Miner](src/Miner.cpp) provides prepared, ready-gated worker sessions for sequential, threaded, and MPI mining. Thread pools stop promptly on a local proof. In regular CLI MPI mode, ranks coordinate after their local searches complete; the benchmark instead shares a named atomic stop state, so the first proof found stops workers on all active ranks before they synchronize and select/broadcast that proof. Only the main/coordinator thread calls MPI under `MPI_THREAD_FUNNELED`.
- [MinerFactory](src/MinerFactory.cpp) maps the `sequential`, `threads` and `mpi` CLI modes to the corresponding miner. The CLI creates one miner through the factory and uses the same operation for each candidate.
- [Blockchain](src/Blockchain.cpp) starts with a genesis block whose previous hash is `"0"`. Its index, timestamp, difficulty and nonce are all zero. The public API creates candidates, appends validated blocks, exposes the read-only block list, and validates the chain. Difficulty is chosen from the configured adjustment interval and block timestamps.

<hr>

## Scope Notes

- The benchmark requires one six-rank MPI launch to coordinate its fixed schedule and subgroup variants. MPI-6 completion uses `MPI_COMM_WORLD`; smaller subgroups release idle world ranks with point-to-point messages before the world-level release barrier.
- Pilot runs and the full 25-trial campaign are measurement workloads, not routine tests. CTest validates infrastructure and does not run either campaign.

<hr>