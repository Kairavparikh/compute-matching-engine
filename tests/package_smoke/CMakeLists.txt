cmake_minimum_required(VERSION 3.20)

project(cme_package_smoke LANGUAGES CXX)

find_package(cme CONFIG REQUIRED)

add_executable(cme_package_smoke main.cpp)
target_link_libraries(cme_package_smoke PRIVATE cme::cme)
