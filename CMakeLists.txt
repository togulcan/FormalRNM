cmake_minimum_required(VERSION 3.20)

project(
  formalrnm
  VERSION 0.1.0
  DESCRIPTION "Bounded model checker for SystemVerilog Real Number Models"
  HOMEPAGE_URL "https://github.com/formalrnm/formalrnm"
  LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Global settings
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE
      RelWithDebInfo
      CACHE STRING "Build type" FORCE)
endif()

option(FORMALRNM_BUILD_TESTS "Build the FormalRNM test suite" ON)
option(FORMALRNM_WERROR "Treat compiler warnings as errors" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(FetchContent)

# ---------------------------------------------------------------------------
# Dependency: slang (IEEE 1800 SystemVerilog frontend)
# ---------------------------------------------------------------------------
set(FORMALRNM_SLANG_VERSION
    "v12.2"
    CACHE STRING "slang git tag to fetch when no installed package is found")

find_package(slang CONFIG QUIET)
if(NOT slang_FOUND)
  message(STATUS "slang: fetching ${FORMALRNM_SLANG_VERSION} via FetchContent")
  set(SLANG_INCLUDE_TOOLS OFF CACHE BOOL "" FORCE)
  set(SLANG_INCLUDE_TESTS OFF CACHE BOOL "" FORCE)
  set(SLANG_INCLUDE_DOCS OFF CACHE BOOL "" FORCE)
  set(SLANG_INCLUDE_PYLIB OFF CACHE BOOL "" FORCE)
  set(SLANG_INCLUDE_INSTALL OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    slang
    GIT_REPOSITORY https://github.com/MikePopoloski/slang.git
    GIT_TAG ${FORMALRNM_SLANG_VERSION}
    GIT_SHALLOW ON
    SYSTEM)
  FetchContent_MakeAvailable(slang)
else()
  message(STATUS "slang: using installed package ${slang_VERSION}")
endif()

# ---------------------------------------------------------------------------
# Dependency: Z3 (SMT backend, C++ API)
# ---------------------------------------------------------------------------
find_package(Z3Lib REQUIRED) # cmake/FindZ3Lib.cmake -> target formalrnm::z3

# ---------------------------------------------------------------------------
# Core library
# ---------------------------------------------------------------------------
add_library(
  formalrnm_core
  src/frontend.cpp
  src/ir.cpp
  src/lower.cpp
  src/bmc.cpp
  src/vcd.cpp)
add_library(formalrnm::core ALIAS formalrnm_core)

target_include_directories(
  formalrnm_core PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(formalrnm_core PUBLIC slang::slang formalrnm::z3)
target_compile_features(formalrnm_core PUBLIC cxx_std_20)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(formalrnm_core PRIVATE -Wall -Wextra -Wpedantic)
  if(FORMALRNM_WERROR)
    target_compile_options(formalrnm_core PRIVATE -Werror)
  endif()
elseif(MSVC)
  target_compile_options(formalrnm_core PRIVATE /W4 /permissive-)
endif()

# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------
add_executable(formalrnm src/main.cpp)
target_link_libraries(formalrnm PRIVATE formalrnm::core)

install(TARGETS formalrnm RUNTIME DESTINATION bin)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(FORMALRNM_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
