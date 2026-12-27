# LendLoop blockchain

A C++20 program that records sample lending events in a blockchain and mines blocks using SHA-256 Proof-of-Work. Run it sequentially or with multiple threads on one computer.

Each run starts with the same genesis block and keeps the chain in memory until the program exits. The examples use generated events such as `Loan 1` and `Loan 2`. No LendLoop backend or database is required.

## Getting started

You need CMake 3.20 or newer, a C++20 compiler with thread support, and OpenSSL development files for `libcrypto`. Run the following commands from the project root.

### Linux

On Ubuntu or Debian, install the build tools and OpenSSL headers.

```sh
sudo apt install build-essential cmake libssl-dev
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
./build-release/PPR_projektna sequential 3 2
./build-release/PPR_projektna threads 3 2 4
```

### Windows with CLion and MinGW

If you already have a compatible OpenSSL installation, set `OPENSSL_ROOT_DIR` in your CMake profile if CMake cannot find it. Otherwise, use PowerShell to extract the MSYS2 x64 MinGW package into the Git-ignored `.deps/` directory. CMake detects this location automatically.

```powershell
New-Item -ItemType Directory -Force .deps
curl.exe -fLsS https://repo.msys2.org/mingw/mingw64/mingw-w64-x86_64-openssl-3.6.5-1-any.pkg.tar.zst -o .deps/openssl.tar.zst
tar -xf .deps/openssl.tar.zst -C .deps mingw64/include mingw64/lib/libcrypto.a mingw64/lib/libssl.a
```

Open the project root in CLion and reload CMake. Select the Release profile and run `PPR_projektna`. Under **Run → Edit Configurations**, set **Program arguments** to `threads 3 2 4` to mine two blocks with four workers.

## Command-line usage

```text
PPR_projektna sequential [difficulty] [blocks]
PPR_projektna threads [difficulty] [blocks] [workers]
```

With no arguments, the program mines two blocks sequentially at difficulty 3.

| Argument | Meaning | Default |
| --- | --- | --- |
| `difficulty` | Required leading hexadecimal zeroes in the hash, from 0 to 64 | 3 |
| `blocks` | Number of new blocks after genesis, at least 1 | 2 |
| `workers` | Positive thread count for `threads` mode | Hardware concurrency, or 1 if unknown |

Start with difficulty 3 or 4. Each additional zero multiplies the expected number of attempts by 16, so high values can make a run impractical.

The program prints each mined block and a final summary. For example, a successful run might end with

```text
SUMMARY mode=threads threads=4 difficulty=3 blocks=2 mining_us=2479 valid=1
```

`valid=1` means the entire chain passed validation. `mining_us` measures total time in microseconds spent mining, including thread startup and joining. It excludes validation and printing. Runs can use different timestamps and find different nonces, so individual timings are unsuitable for measuring speedup.

## Tests

Run `blockchain_tests` in CLion or use CTest with your build directory.

```sh
ctest --test-dir build-release --output-on-failure
```

The tests cover SHA-256 encoding, genesis, sequential and threaded mining, block rejection and detection of changes to an existing chain. Tests are enabled by default. Configure with `-DBUILD_TESTING=OFF` to skip building them.

## How it works

The CLI in [src/main.cpp](src/main.cpp) and the [tests](tests/tests.cpp) both link to `blockchain_core`. Its public headers are in [include/](include/).

- [Block](src/Block.cpp) calculates a 64-character lowercase hexadecimal digest. The input is `index + data + timestamp + previousHash + difficulty + nonce`, concatenated without separators. Numbers use decimal text and timestamps use Unix seconds.
- [Miner](src/Miner.cpp) tries nonces from zero in sequential mode. With four workers, worker 0 tries 0, 4, 8 and worker 1 tries 1, 5, 9. Each worker has its own sequence and reads the same candidate. An atomic flag selects one winner. The caller waits for every worker to finish before reading the result.
- [Blockchain](src/Blockchain.cpp) starts with a genesis block whose previous hash is `"0"`. Its index, timestamp, difficulty and nonce are all zero. Before appending a block, the chain checks its index, link to the previous block, required zeroes and recalculated hash.

## Remaining work

- **Distributed mining.** Mining currently runs in one process. MPI support will need to divide nonce ranges across processes, choose worker counts per node and stop all nodes when a solution is found.
- **Adaptive difficulty.** The CLI uses one difficulty for the entire run. The next step is to adjust it periodically using recent block timestamps and a target block interval.
- **Performance evaluation.** Compare sequential, threaded and distributed mining at fixed and adaptive difficulty. The evaluation still needs repeated measurements, energy consumption data and speedup graphs for different process and thread counts.
