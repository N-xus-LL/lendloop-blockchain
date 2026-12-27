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

add_library(blockchain_core src/Block.cpp src/Blockchain.cpp src/Config.cpp src/Miner.cpp src/MinerFactory.cpp)
target_include_directories(blockchain_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(blockchain_core PUBLIC OpenSSL::Crypto Threads::Threads)

add_executable(PPR_projektna src/main.cpp)
target_link_libraries(PPR_projektna PRIVATE blockchain_core)

option(BUILD_TESTING "Build automated tests" ON)
if(BUILD_TESTING)
    enable_testing()
    add_executable(blockchain_tests tests/tests.cpp)
    target_link_libraries(blockchain_tests PRIVATE blockchain_core)
    add_test(NAME blockchain_tests COMMAND blockchain_tests)
endif()
