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
option(FORMALRNM_BUILD_PYTHON "Build Python bindings (nanobind)" ON)
option(FORMALRNM_ENABLE_TCL "Enable Tcl scripting interface (libtcl)" ON)
option(FORMALRNM_WERROR "Treat compiler warnings as errors" OFF)
option(FORMALRNM_COVERAGE
       "Enable gcov coverage instrumentation on FormalRNM targets" OFF)

if(FORMALRNM_BUILD_PYTHON)
  # Static libraries linked into the Python extension module must be PIC, and
  # slang's mimalloc malloc-override is incompatible with dlopen'd Python modules.
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  set(SLANG_USE_MIMALLOC OFF CACHE BOOL "" FORCE)
endif()

if(CMAKE_CXX_FLAGS MATCHES "fsanitize=address")
  # mimalloc's malloc override conflicts with AddressSanitizer interception.
  set(SLANG_USE_MIMALLOC OFF CACHE BOOL "" FORCE)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(FetchContent)

function(formalrnm_apply_warnings target)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic
                                             -Wno-missing-field-initializers)
    if(FORMALRNM_WERROR)
      target_compile_options(${target} PRIVATE -Werror)
    endif()
    if(FORMALRNM_COVERAGE)
      target_compile_options(${target} PRIVATE --coverage -O0)
      target_link_options(${target} PRIVATE --coverage)
    endif()
  elseif(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive-)
  endif()
endfunction()

# ---------------------------------------------------------------------------
# Dependency: tomlplusplus (resolved first so slang can reuse Conan's package)
# ---------------------------------------------------------------------------
find_package(tomlplusplus 3.4 CONFIG QUIET)
if(NOT tomlplusplus_FOUND)
  FetchContent_Declare(
    tomlplusplus
    GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
    GIT_TAG v3.4.0
    GIT_SHALLOW ON
    SYSTEM)
  FetchContent_MakeAvailable(tomlplusplus)
endif()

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
#
# Whether and how fast Z3 finds a proof differs between versions, so an installed Z3 is used only on
# request (Z3_ROOT).
# ---------------------------------------------------------------------------
if(Z3_ROOT OR DEFINED ENV{Z3_ROOT})
  unset(Z3_DIR CACHE) # may point to the Z3 of an earlier configuration
else()
  include(BuildZ3)
endif()
find_package(Z3Lib REQUIRED) # cmake/FindZ3Lib.cmake -> target formalrnm::z3

# ---------------------------------------------------------------------------
# Dependency: Tcl (optional scripting & REPL layer)
# ---------------------------------------------------------------------------
if(FORMALRNM_ENABLE_TCL)
  find_package(TclLib REQUIRED) # cmake/FindTclLib.cmake -> target formalrnm::tcl
endif()

# ---------------------------------------------------------------------------
# Dependency: Catch2 v3 (for per-library unit tests and integration tests)
# ---------------------------------------------------------------------------
if(FORMALRNM_BUILD_TESTS)
  enable_testing()
  find_package(Catch2 3 CONFIG QUIET)
  if(NOT Catch2_FOUND)
    FetchContent_Declare(
      Catch2
      GIT_REPOSITORY https://github.com/catchorg/Catch2.git
      GIT_TAG v3.16.1
      GIT_SHALLOW ON
      SYSTEM)
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
  endif()
  include(Catch OPTIONAL)
endif()

# ---------------------------------------------------------------------------
# Libraries, Python bindings & CLI
# ---------------------------------------------------------------------------
add_subdirectory(src)

# ---------------------------------------------------------------------------
# Integration & regression tests
# ---------------------------------------------------------------------------
if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(tests)
endif()
