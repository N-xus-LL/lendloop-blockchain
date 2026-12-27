cmake_minimum_required(VERSION 3.20)
project(PPR_projektna LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MINGW AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.deps/mingw64" AND NOT OPENSSL_ROOT_DIR)
    set(OPENSSL_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.deps/mingw64")
    set(OPENSSL_USE_STATIC_LIBS TRUE)
endif()
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)
find_package(MPI REQUIRED COMPONENTS CXX)

add_library(blockchain_core src/Block.cpp src/BlockSerialization.cpp src/Blockchain.cpp src/Config.cpp src/Miner.cpp src/MinerFactory.cpp)
target_include_directories(blockchain_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(blockchain_core PUBLIC OpenSSL::Crypto Threads::Threads MPI::MPI_CXX)

add_executable(PPR_projektna src/main.cpp)
target_link_libraries(PPR_projektna PRIVATE blockchain_core)

option(BUILD_TESTING "Build automated tests" ON)
if(BUILD_TESTING)
    enable_testing()
    add_executable(blockchain_tests tests/tests.cpp)
    target_link_libraries(blockchain_tests PRIVATE blockchain_core)
    add_test(NAME blockchain_tests COMMAND blockchain_tests)

    add_executable(blockchain_mpi_tests tests/mpi_tests.cpp)
    target_link_libraries(blockchain_mpi_tests PRIVATE blockchain_core)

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
