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

option(BUILD_TESTING "Build Automated Tests" ON)
if(BUILD_TESTING)
    enable_testing()
    add_executable(LoopChain-Tests tests/Tests.cpp ${LOOPCHAIN_CORE_SOURCES})
    target_include_directories(LoopChain-Tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(LoopChain-Tests PRIVATE OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)
    set_target_properties(LoopChain-Tests PROPERTIES OUTPUT_NAME "loopchain-tests")
    add_test(NAME "LoopChain – Tests" COMMAND LoopChain-Tests)

    add_executable(blockchain_mpi_tests tests/mpi_tests.cpp ${LOOPCHAIN_CORE_SOURCES})
    target_include_directories(blockchain_mpi_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(blockchain_mpi_tests PRIVATE OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)

    foreach(process_count IN ITEMS 2 4)
        add_test(
            NAME blockchain_mpi_tests_${process_count}_ranks
            COMMAND
                ${MPIEXEC_EXECUTABLE}
                ${MPIEXEC_NUMPROC_FLAG} ${process_count}
                ${MPIEXEC_PREFLAGS}
                $<TARGET_FILE:blockchain_mpi_tests>
                ${MPIEXEC_POSTFLAGS}
        )
        set_tests_properties(blockchain_mpi_tests_${process_count}_ranks PROPERTIES
            PROCESSORS ${process_count}
            TIMEOUT 60
            ENVIRONMENT "OMPI_ALLOW_RUN_AS_ROOT=1;OMPI_ALLOW_RUN_AS_ROOT_CONFIRM=1"
        )
    endforeach()
endif()
