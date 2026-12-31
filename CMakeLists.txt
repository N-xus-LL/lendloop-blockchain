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
    src/SharedStopSignal.cpp
)

add_executable(LoopChain-Core src/Main.cpp ${LOOPCHAIN_CORE_SOURCES})
target_include_directories(LoopChain-Core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(LoopChain-Core PRIVATE OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)
set_target_properties(LoopChain-Core PROPERTIES OUTPUT_NAME "loopchain-core")

string(REPLACE ";" "|" LOOPCHAIN_MPIEXEC_PREFLAGS "${MPIEXEC_PREFLAGS}")
string(REPLACE ";" "|" LOOPCHAIN_MPIEXEC_POSTFLAGS "${MPIEXEC_POSTFLAGS}")
function(add_loopchain_benchmark_launcher target output_name pilot)
    add_executable(${target}
        src/BenchmarkPilotLauncher.cpp
        src/Benchmark.cpp
        src/MeasurementSchedule.cpp
        src/MeasurementCache.cpp
        src/MeasurementStats.cpp
        ${LOOPCHAIN_CORE_SOURCES}
    )
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(${target} PRIVATE OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)
    target_compile_definitions(${target} PRIVATE
        "LOOPCHAIN_MPIEXEC_PATH=\"${MPIEXEC_EXECUTABLE}\""
        "LOOPCHAIN_MPIEXEC_NUMPROC_FLAG=\"${MPIEXEC_NUMPROC_FLAG}\""
        "LOOPCHAIN_MPIEXEC_PREFLAGS=\"${LOOPCHAIN_MPIEXEC_PREFLAGS}\""
        "LOOPCHAIN_MPIEXEC_POSTFLAGS=\"${LOOPCHAIN_MPIEXEC_POSTFLAGS}\""
        "LOOPCHAIN_BENCHMARK_PATH=\"$<TARGET_FILE:${target}>\""
        "LOOPCHAIN_MEASUREMENTS_CACHE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/measurements-cache\""
        "LOOPCHAIN_BENCHMARK_PILOT=${pilot}"
    )
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "${output_name}")
endfunction()

add_loopchain_benchmark_launcher(LoopChain-Benchmark "loopchain-benchmark" 0)
add_loopchain_benchmark_launcher(LoopChain-Benchmark-Pilot "loopchain-benchmark-pilot" 1)

option(BUILD_TESTING "Build Automated Tests" ON)
if(BUILD_TESTING)
    enable_testing()
    add_executable(LoopChain-Tests-Core tests/TestsCore.cpp ${LOOPCHAIN_CORE_SOURCES})
    target_include_directories(LoopChain-Tests-Core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(LoopChain-Tests-Core PRIVATE OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)
    set_target_properties(LoopChain-Tests-Core PROPERTIES OUTPUT_NAME "loopchain-tests")
    add_test(NAME "LoopChain – Tests: Core" COMMAND LoopChain-Tests-Core)

    add_executable(LoopChain-Tests-Measurement
            tests/TestsMeasurement.cpp
        src/MeasurementSchedule.cpp
        src/MeasurementCache.cpp
        src/MeasurementStats.cpp
    )
    target_include_directories(LoopChain-Tests-Measurement PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(LoopChain-Tests-Measurement PRIVATE OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)
    set_target_properties(LoopChain-Tests-Measurement PROPERTIES OUTPUT_NAME "loopchain-tests-measurement")
    add_test(NAME "LoopChain – Tests: Measurement" COMMAND LoopChain-Tests-Measurement)

    add_executable(LoopChain-Tests-MPI tests/TestsMPI.cpp ${LOOPCHAIN_CORE_SOURCES})
    target_include_directories(LoopChain-Tests-MPI PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(LoopChain-Tests-MPI PRIVATE OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)
    set_target_properties(LoopChain-Tests-MPI PROPERTIES OUTPUT_NAME "loopchain-tests-mpi")
    add_test(NAME "LoopChain – Tests: MPI"
        COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 6 ${MPIEXEC_PREFLAGS}
                $<TARGET_FILE:LoopChain-Tests-MPI> ${MPIEXEC_POSTFLAGS})
    set_tests_properties("LoopChain – Tests: MPI" PROPERTIES
        PROCESSORS 6
        TIMEOUT 120
        ENVIRONMENT "OMPI_ALLOW_RUN_AS_ROOT=1;OMPI_ALLOW_RUN_AS_ROOT_CONFIRM=1"
    )
endif()
