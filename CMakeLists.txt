cmake_minimum_required(VERSION 3.20)

project(compute_matching_engine VERSION 0.4.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(Threads REQUIRED)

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
    src/scheduler.cpp
    src/trace.cpp
    src/live_data.cpp
    src/csv.cpp
)
add_library(cme::cme ALIAS cme)
target_link_libraries(cme PUBLIC Threads::Threads)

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

install(
    TARGETS cme
    EXPORT cmeTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
install(
    DIRECTORY include/cme
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.hpp"
)
configure_package_config_file(
    cmake/cmeConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/cmeConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cme
)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/cmeConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(
    EXPORT cmeTargets
    FILE cmeTargets.cmake
    NAMESPACE cme::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cme
)
install(
    FILES
        ${CMAKE_CURRENT_BINARY_DIR}/cmeConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/cmeConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/cme
)

add_executable(cme_cli apps/cme_cli.cpp)
target_link_libraries(cme_cli PRIVATE cme::cme)

add_executable(cme_sim apps/cme_sim.cpp)
target_link_libraries(cme_sim PRIVATE cme::cme)

add_executable(cme_scheduler_experiment apps/cme_scheduler_experiment.cpp)
target_link_libraries(cme_scheduler_experiment PRIVATE cme::cme)

add_executable(cme_live_data apps/cme_live_data.cpp)
target_link_libraries(cme_live_data PRIVATE cme::cme)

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
    add_executable(cme_scheduler_tests tests/scheduler_tests.cpp)
    target_link_libraries(cme_scheduler_tests PRIVATE cme::cme)
    add_test(NAME cme_scheduler_tests COMMAND cme_scheduler_tests)
    add_executable(cme_trace_tests tests/trace_tests.cpp)
    target_link_libraries(cme_trace_tests PRIVATE cme::cme)
    add_test(NAME cme_trace_tests COMMAND cme_trace_tests)
    add_executable(cme_live_data_tests tests/live_data_tests.cpp)
    target_link_libraries(cme_live_data_tests PRIVATE cme::cme)
    add_test(NAME cme_live_data_tests COMMAND cme_live_data_tests)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME cme_collector_tests
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/collector_tests.py
        )
    endif()
    configure_file(
        tests/package_smoke/run.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/package_smoke.cmake
        @ONLY
    )
    add_test(
        NAME cme_package_smoke
        COMMAND ${CMAKE_COMMAND} -P
            ${CMAKE_CURRENT_BINARY_DIR}/package_smoke.cmake
    )
endif()
