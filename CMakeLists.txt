cmake_minimum_required(VERSION 4.4.2)
project(LoopChain LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MINGW AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.deps/mingw64" AND NOT OPENSSL_ROOT_DIR)
    set(OPENSSL_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.deps/mingw64")
    set(OPENSSL_USE_STATIC_LIBS TRUE)
endif()
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)
find_package(MPI REQUIRED COMPONENTS CXX)

set(LOOPCHAIN_CORE_SOURCES
    src/Block.cpp
    src/BlockSerialization.cpp
    src/Blockchain.cpp
    src/Config.cpp
    src/Miner.cpp
    src/MinerFactory.cpp
)

add_executable(LoopChain-Core src/Main.cpp ${LOOPCHAIN_CORE_SOURCES})
target_include_directories(LoopChain-Core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(LoopChain-Core PRIVATE OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)
set_target_properties(LoopChain-Core PROPERTIES OUTPUT_NAME "loopchain-core")

add_executable(LoopChain-Benchmark
        src/Benchmark.cpp
    src/MeasurementCache.cpp
    src/MeasurementStats.cpp
    ${LOOPCHAIN_CORE_SOURCES}
)
target_include_directories(LoopChain-Benchmark PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(LoopChain-Benchmark PRIVATE OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)
set_target_properties(LoopChain-Benchmark PROPERTIES OUTPUT_NAME "loopchain-benchmark" ENVIRONMENT "--cached")

option(BUILD_TESTING "Build Automated Tests" ON)
if(BUILD_TESTING)
    enable_testing()
    add_executable(LoopChain-Tests tests/Tests.cpp ${LOOPCHAIN_CORE_SOURCES})
    target_include_directories(LoopChain-Tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(LoopChain-Tests PRIVATE OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)
    set_target_properties(LoopChain-Tests PROPERTIES OUTPUT_NAME "loopchain-tests")
    add_test(NAME "LoopChain – Tests" COMMAND LoopChain-Tests)

    add_executable(LoopChain-Tests-Measurement
        tests/MeasurementTests.cpp
        src/MeasurementCache.cpp
        src/MeasurementStats.cpp
    )
    target_include_directories(LoopChain-Tests-Measurement PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    set_target_properties(LoopChain-Tests-Measurement PROPERTIES OUTPUT_NAME "loopchain-tests-measurement")
    add_test(NAME "LoopChain – Tests: Measurement" COMMAND LoopChain-Tests-Measurement)

    add_executable(LoopChain-Tests-MPI tests/Tests_MPI.cpp ${LOOPCHAIN_CORE_SOURCES})
    target_include_directories(LoopChain-Tests-MPI PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(LoopChain-Tests-MPI PRIVATE OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)
    set_target_properties(LoopChain-Tests-MPI PROPERTIES OUTPUT_NAME "loopchain-tests-mpi")
    add_test(NAME "LoopChain – Tests: MPI" COMMAND LoopChain-Tests-MPI)
    set_tests_properties("LoopChain – Tests: MPI" PROPERTIES
        PROCESSORS 4
        TIMEOUT 120
        ENVIRONMENT "OMPI_ALLOW_RUN_AS_ROOT=1;OMPI_ALLOW_RUN_AS_ROOT_CONFIRM=1"
    )
endif()
