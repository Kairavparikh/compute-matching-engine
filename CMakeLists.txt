cmake_minimum_required(VERSION 3.20)

project(compute_matching_engine VERSION 0.2.0 LANGUAGES CXX)

option(CME_BUILD_TESTS "Build the test suite" ON)
option(CME_BUILD_BENCHMARKS "Build the synthetic benchmark" ON)
option(CME_ENABLE_SANITIZERS "Enable address and undefined behavior sanitizers" OFF)
option(CME_ENABLE_THREAD_SANITIZER "Enable ThreadSanitizer" OFF)

if(CME_ENABLE_SANITIZERS AND CME_ENABLE_THREAD_SANITIZER)
    message(FATAL_ERROR "AddressSanitizer and ThreadSanitizer cannot be combined")
endif()

add_library(cme
    src/engine.cpp
    src/concurrent_engine.cpp
    src/auction.cpp
    src/pricing.cpp
    src/distributed.cpp
    src/prediction_market.cpp
    src/csv.cpp
)
add_library(cme::cme ALIAS cme)

target_include_directories(cme PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(cme PUBLIC cxx_std_20)
target_compile_options(cme PRIVATE
    $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-Wall;-Wextra;-Wpedantic;-Wconversion;-Wshadow>
)

if(CME_ENABLE_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(cme PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(cme PUBLIC -fsanitize=address,undefined)
endif()

if(CME_ENABLE_THREAD_SANITIZER AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(cme PUBLIC -fsanitize=thread -fno-omit-frame-pointer)
    target_link_options(cme PUBLIC -fsanitize=thread)
endif()

add_executable(cme_cli apps/cme_cli.cpp)
target_link_libraries(cme_cli PRIVATE cme::cme)

add_executable(cme_sim apps/cme_sim.cpp)
target_link_libraries(cme_sim PRIVATE cme::cme)

if(CME_BUILD_BENCHMARKS)
    add_executable(cme_benchmark benchmarks/benchmark.cpp)
    target_link_libraries(cme_benchmark PRIVATE cme::cme)
    add_executable(cme_sharded_benchmark benchmarks/sharded_benchmark.cpp)
    target_link_libraries(cme_sharded_benchmark PRIVATE cme::cme)
endif()

include(CTest)
if(BUILD_TESTING AND CME_BUILD_TESTS)
    add_executable(cme_tests tests/engine_tests.cpp)
    target_link_libraries(cme_tests PRIVATE cme::cme)
    add_test(NAME cme_tests COMMAND cme_tests)
    add_executable(cme_future_tests tests/future_phases_tests.cpp)
    target_link_libraries(cme_future_tests PRIVATE cme::cme)
    add_test(NAME cme_future_tests COMMAND cme_future_tests)
endif()
