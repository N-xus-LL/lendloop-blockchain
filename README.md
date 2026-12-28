<hr>

# LoopChain

A `C++20` program that records sample lending events in a blockchain and mines blocks using `SHA-256 Proof-of-Work` – run it sequentially or with multiple threads on one computer.

Each run starts with the same genesis block and keeps the chain in memory until the program exits. The examples use generated events such as `Loan 1` and `Loan 2`; no backend or database is required for runs.

<hr>

## Getting Started

### Requirements:
- `CMake` 4.4.2+
- `C++20` compiler with thread support
- `OpenSSL` development files for `libcrypto`

Run the following commands from the project root:

### Linux

On Ubuntu or Debian, install the build tools and OpenSSL headers.

```sh
sudo apt install build-essential cmake libssl-dev
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
./build-release/loopchain-core sequential 3 2
./build-release/loopchain-core threads 3 2 4
```

### Windows (CLion & MinGW)

If you already have a compatible OpenSSL installation, set `OPENSSL_ROOT_DIR` in your CMake profile if CMake cannot find it. Otherwise, use PowerShell to extract the MSYS2 x64 MinGW package into the Git-ignored `.deps/` directory. CMake detects this location automatically.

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
brew install cmake openssl@3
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
```

With no arguments, the program mines two blocks sequentially at difficulty 3.

| Argument | Meaning | Default |
| --- | --- | --- |
| `difficulty` | Initial required leading hexadecimal zeroes in the hash, from 0 to 64 | 3 |
| `blocks` | Number of new blocks after genesis, at least 1 | 2 |
| `workers` | Positive thread count for `threads` mode | Hardware concurrency, or 1 if unknown |

Start with difficulty 3 or 4. Each additional zero multiplies the expected number of attempts by 16, so high values can make a run impractical. The difficulty adjusts after each 10 mined blocks using a 10-second target interval. It rises by 1 when the measured window is strictly less than half the expected time, falls by 1 when it is strictly more than twice the expected time, and otherwise stays the same. Difficulty is kept between 0 and 64.

The program prints each mined block and a final summary. For example, a successful run might end with:

```text
• Blockchain Work Summary: blocks = 2, mining_us = 4150, valid = 1
```

`valid = 1` means the entire chain passed validation. `mining_us` measures total time in microseconds spent mining, including thread startup and joining. It excludes validation and printing. Runs can use different timestamps and find different nonces, so individual timings are unsuitable for measuring speedup.

<hr>

## Tests

Run `LoopChain-Tests` in CLion or use CTest with your build directory. The test executable is named `loopchain-tests`, and CTest displays it as `LoopChain – Tests`.

```sh
ctest --test-dir build-release --output-on-failure
```

The tests cover SHA-256 encoding, genesis, sequential and threaded mining, factory mode selection, adaptive-difficulty boundaries and consecutive windows, block rejection, and detection of changes to an existing chain. Tests are enabled by default. Configure with `-DBUILD_TESTING=OFF` to skip building them.

<hr>

## How It Works

The CLI in [src/Main.cpp](src/Main.cpp) and the [tests](tests/Tests.cpp) are built from the same core implementation sources. Public headers use the `.hpp` extension and are in [include/](include/).

- [Block](src/Block.cpp) calculates a 64-character lowercase hexadecimal digest. The input is `index + data + timestamp + previousHash + difficulty + nonce`, concatenated without separators. Numbers use decimal text and timestamps use Unix seconds.
- [Miner](src/Miner.cpp) defines one `mine(candidate)` operation, implemented by sequential and threaded miners. With four workers, worker 0 tries 0, 4, 8 and worker 1 tries 1, 5, 9. Each worker has its own sequence and reads the same candidate. An atomic flag selects one winner, and the caller waits for every worker before reading the result.
- [MinerFactory](src/MinerFactory.cpp) maps the `sequential` and `threads` CLI modes to the corresponding miner. The CLI creates one miner through the factory and uses the same operation for each candidate.
- [Blockchain](src/Blockchain.cpp) starts with a genesis block whose previous hash is `"0"`. Its index, timestamp, difficulty and nonce are all zero. The public API creates candidates, appends validated blocks, exposes the read-only block list, and validates the chain. Difficulty is chosen from the configured adjustment interval and block timestamps.

<hr>

## Scope Notes

- MPI/distributed mining is outside this implementation's scope; mining remains local to one process.
- Assignment performance/energy measurements and presentation materials are separate deliverables and are not generated by this project workflow.

<hr>