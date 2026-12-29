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
- An MPI implementation (Open MPI or MPICH)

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
| `workers` | Positive thread count per process for `threads` or `mpi` mode | Hardware concurrency, or 1 if unknown |

Start with difficulty 3 or 4. Each additional zero multiplies the expected number of attempts by 16, so high values can make a run impractical. The difficulty adjusts after each 10 mined blocks using a 10-second target interval. It rises by 1 when the measured window is strictly less than half the expected time, falls by 1 when it is strictly more than twice the expected time, and otherwise stays the same. Difficulty is kept between 0 and 64.

The program prints each mined block and a final summary. For example, a successful run might end with:

```text
• Blockchain Summary mode=threads threads=4 initial_difficulty=3 difficulty=3 blocks=2 mining_us=2479 valid=1
```

`valid = 1` means the entire chain passed validation. `mining_us` measures total time in microseconds spent mining, including thread startup and joining. It excludes validation and printing. Runs can use different timestamps and find different nonces, so individual timings are unsuitable for measuring speedup.

<hr>

## Tests

Run `LoopChain-Tests` or `LoopChain-Tests-MPI` directly in CLion. The executables are named `loopchain-tests` and `loopchain-tests-mpi`; the MPI test runner starts its own 2- and 4-rank test runs.

```sh
ctest --test-dir build-release --output-on-failure
```

CTest runs the regular `LoopChain – Tests`, `LoopChain – Measurement Tests`, and `LoopChain – MPI Tests` suites. The regular tests cover SHA-256 encoding, genesis, sequential and threaded mining, factory mode selection, adaptive-difficulty boundaries and consecutive windows, block rejection, and block serialization. The measurement tests cover statistical calculations and RAPL counter wraparound. The MPI tests cover candidate broadcast from rank 0, repeated mining rounds, identical winning blocks on all ranks, invalid constructor arguments, and collective nonce-range exhaustion with both 2 and 4 ranks. The MPI test executable can also be started directly without an `mpiexec` command.

Tests are enabled by default. Configure with `-DBUILD_TESTING=OFF` to skip building them. MPI tests require an MPI implementation that supports dynamic process spawning.

<hr>

## Performance and Energy Measurements

The native C++ executable `loopchain-measure` compares sequential mining with threaded and/or MPI mining. Its defaults are 25 trials, fixed difficulty 6 with one block, and adaptive initial difficulty 5 with 11 blocks. These are workload defaults, not values calculated from a particular machine: difficulty 6 is intended to take seconds on typical hardware, and the adaptive run defaults one level lower to keep its 11-block workload tractable. One fixed-difficulty block isolates the proof-of-work cost without crossing the chain's retarget interval. Expected proof-of-work grows by about 16× per difficulty step, so adjust the values for your hardware. The 11-block adaptive scenario passes the 10-block retarget boundary, so its final block uses the difficulty selected from the preceding timestamp window (which may stay the same).

Each scenario reports per-trial rows followed by mean/median runtime, speedup relative to sequential, mean energy, and the consumption ratio relative to sequential as a percentage delta. For sequential-versus-one-comparison runs, trial order uses the balanced `S-T-T-S` (ABBA) pattern to reduce systematic order effects; when threads and MPI are both selected, their order rotates across trials. This is counterbalancing, not a substitute for a separate warm-up run or control of thermal throttling.

Build the Release target and run the default comparison with two MPI ranks:

```sh
cmake --build build-release --target LoopChain-Measure
mpirun -np 2 ./build-release/loopchain-measure --workers 12
```

By default, the benchmark compares sequential, threaded, and MPI mining (`--mode both`). Launch it with `mpirun` or `mpiexec` to use multiple MPI ranks; running without a launcher gives MPI only one rank. Use `--mode threads` or `--mode mpi` to select a single comparison strategy. The MPI world size comes from the launcher. Fixed and adaptive difficulties are independently configurable; the adaptive run must include at least 11 blocks to cross one adjustment interval.

Every fresh run writes a CSV cache under `measurements-cache/`, keyed by trials, MPI ranks, mode, workers, energy participants/source, and both scenarios' parameters. It stores the complete configuration and each run's strategy, order, runtime, energy (`[MISSING]` when unavailable), and actual block difficulties. Pass `--cached` to load a complete cache for the current configuration without mining; if it is absent, incomplete, or incompatible, the program says so and runs a new benchmark. `--csv PATH` selects a custom cache CSV path. The file is ordinary CSV and can also be used for graphing.

Energy readings use `EnergyMonitor`: on macOS, `proc_pid_rusage` reports energy attributed to each benchmark process without `sudo`; MPI process readings are summed. On Linux, RAPL reports package energy from `/sys/class/powercap/intel-rapl:0/energy_uj`; this is system/package-wide rather than process-exclusive and may require read permission. Unsupported or inaccessible sensors are reported as unavailable; energy is never inferred from runtime. `--no-energy` skips sensor sampling.

<hr>

## How It Works

The CLI in [src/Main.cpp](src/Main.cpp) and the [tests](tests/Tests.cpp) are built from the same core implementation sources. Public headers use the `.hpp` extension and are in [include/](include/).

- [Block](src/Block.cpp) calculates a 64-character lowercase hexadecimal digest. The input is `index + data + timestamp + previousHash + difficulty + nonce`, concatenated without separators. Numbers use decimal text and timestamps use Unix seconds.
- [Miner](src/Miner.cpp) defines one `mine(candidate)` operation, implemented by sequential, threaded and MPI miners. With four local threads, each thread searches a distinct nonce sequence. The MPI miner further partitions that sequence across ranks. Rank 0 broadcasts the candidate (including its timestamp and adjusted difficulty); all ranks mine it locally; periodic `MPI_Allreduce` calls detect when any rank has found a solution; the winning rank is selected and its serialized block is broadcast to all ranks. Only rank 0 appends to and validates the authoritative blockchain. MPI calls are made only by the main thread; local mining runs asynchronously in worker threads.
- [MinerFactory](src/MinerFactory.cpp) maps the `sequential`, `threads` and `mpi` CLI modes to the corresponding miner. The CLI creates one miner through the factory and uses the same operation for each candidate.
- [Blockchain](src/Blockchain.cpp) starts with a genesis block whose previous hash is `"0"`. Its index, timestamp, difficulty and nonce are all zero. The public API creates candidates, appends validated blocks, exposes the read-only block list, and validates the chain. Difficulty is chosen from the configured adjustment interval and block timestamps.

<hr>

## Scope Notes

- The MPI implementation currently uses a periodic collective status check while the local thread teams mine. The polling interval is 2 ms, so a process can continue a small amount of extra work after another rank finds a solution. The polling/communication strategy can be optimized later if benchmarking shows the collective overhead is significant.
- The measurement utility collects benchmark data; final analysis and presentation materials remain separate deliverables.

<hr>