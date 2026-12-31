cmake_minimum_required(VERSION 3.20)
project(vex VERSION 1.3.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(VEX_BUILD_TESTS "Build unit tests" ON)
option(VEX_SANITIZE "Build with address + undefined sanitizers" OFF)

if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
  message(WARNING "vex targets x86-64 first; SIMD/JIT paths will be disabled on ${CMAKE_SYSTEM_PROCESSOR}")
endif()

add_library(vex_warnings INTERFACE)
if(MSVC)
  target_compile_options(vex_warnings INTERFACE /W4 /permissive- /utf-8)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
  target_compile_options(vex_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor)
endif()

if(VEX_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

add_subdirectory(src)

if(VEX_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

option(VEX_BUILD_BENCH "Build micro-benchmarks" ON)
if(VEX_BUILD_BENCH)
  add_executable(vex_regex_bench bench/regex_bench.cpp)
  target_link_libraries(vex_regex_bench PRIVATE vex_core vex_warnings)
endif()
if(VEX_BUILD_BENCH)
  add_executable(vex_query_bench bench/query_bench.cpp)
  target_link_libraries(vex_query_bench PRIVATE vex_core vex_warnings)
endif()

include(GNUInstallDirs)
install(TARGETS vex RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
