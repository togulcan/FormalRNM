# BuildZ3.cmake
#
# Downloads the Z3 release that FormalRNM is tested with, builds it, and makes it available as the
# package `Z3`. This happens during the configuration, once per FORMALRNM_Z3_PREFIX.
#
# Z3 is a build of its own, not a part of ours: it is always optimized and never instrumented,
# because proofs would take far too long with a debug or sanitizer build of Z3.

set(_z3_default_version "5.5.0")
set(_z3_default_sha256 "9de78863789c12a2ff50e6498634aee51590b022593cddbf03c5b645c53c9ff2")

# Not a cache entry, so that an upgrade also reaches existing build folders.
if(NOT FORMALRNM_Z3_VERSION)
  set(FORMALRNM_Z3_VERSION "${_z3_default_version}")
endif()
set(FORMALRNM_Z3_PREFIX
    "${CMAKE_BINARY_DIR}/_deps/z3"
    CACHE PATH "Where Z3 is installed; build folders with the same compiler may share it")

# Everything that the library depends on. A change causes a new build.
string(REGEX REPLACE "-f[^ ]*(sanitize|frame-pointer)[^ ]*" "" _z3_cxx_flags "${CMAKE_CXX_FLAGS}")
string(STRIP "${_z3_cxx_flags}" _z3_cxx_flags)
set(_z3_key "${FORMALRNM_Z3_VERSION}|${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
string(APPEND _z3_key "|${CMAKE_SYSTEM_PROCESSOR}|${_z3_cxx_flags}")

# Only one build folder at a time may install to the prefix.
file(LOCK "${FORMALRNM_Z3_PREFIX}" DIRECTORY GUARD FILE)

set(_z3_stamp "${FORMALRNM_Z3_PREFIX}/formalrnm-z3.txt")
set(_z3_built "")
if(EXISTS "${_z3_stamp}")
  file(READ "${_z3_stamp}" _z3_built)
endif()

if(NOT _z3_built STREQUAL _z3_key)
  set(_z3_work "${CMAKE_BINARY_DIR}/_deps/z3-build")
  file(REMOVE_RECURSE "${_z3_work}")
  file(REMOVE "${_z3_stamp}")

  message(STATUS "Z3: downloading ${FORMALRNM_Z3_VERSION}")
  set(_z3_expected "")
  if(FORMALRNM_Z3_VERSION STREQUAL _z3_default_version)
    set(_z3_expected EXPECTED_HASH "SHA256=${_z3_default_sha256}")
  endif()
  file(
    DOWNLOAD
    "https://github.com/Z3Prover/z3/archive/refs/tags/z3-${FORMALRNM_Z3_VERSION}.tar.gz"
    "${_z3_work}/z3.tar.gz" ${_z3_expected}
    STATUS _z3_status)
  list(GET _z3_status 0 _z3_error)
  if(_z3_error)
    list(GET _z3_status 1 _z3_message)
    message(FATAL_ERROR "Z3: the download failed: ${_z3_message}\n"
                        "To use an installed Z3 instead, set Z3_ROOT.")
  endif()
  file(ARCHIVE_EXTRACT INPUT "${_z3_work}/z3.tar.gz" DESTINATION "${_z3_work}/src")

  set(_z3_args
      "-DCMAKE_BUILD_TYPE=Release"
      "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
      "-DCMAKE_CXX_FLAGS=${_z3_cxx_flags}"
      "-DCMAKE_POSITION_INDEPENDENT_CODE=ON" # for the Python module
      "-DCMAKE_INSTALL_PREFIX=${FORMALRNM_Z3_PREFIX}"
      "-DCMAKE_INSTALL_LIBDIR=lib"
      "-DZ3_BUILD_LIBZ3_SHARED=OFF"
      "-DZ3_BUILD_EXECUTABLE=OFF"
      "-DZ3_BUILD_TEST_EXECUTABLES=OFF"
      "-DZ3_ENABLE_EXAMPLE_TARGETS=OFF")
  foreach(_var CMAKE_C_COMPILER CMAKE_MAKE_PROGRAM CMAKE_OSX_ARCHITECTURES
               CMAKE_OSX_DEPLOYMENT_TARGET CMAKE_OSX_SYSROOT)
    if(${_var})
      list(APPEND _z3_args "-D${_var}=${${_var}}")
    endif()
  endforeach()

  cmake_host_system_information(RESULT _z3_jobs QUERY NUMBER_OF_LOGICAL_CORES)
  message(STATUS "Z3: building ${FORMALRNM_Z3_VERSION}, which takes several minutes")
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -G "${CMAKE_GENERATOR}" -S
            "${_z3_work}/src/z3-z3-${FORMALRNM_Z3_VERSION}" -B "${_z3_work}/build" ${_z3_args}
    COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${_z3_work}/build" --config Release --target install
            --parallel ${_z3_jobs}
    COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)

  file(WRITE "${_z3_stamp}" "${_z3_key}")
  file(REMOVE_RECURSE "${_z3_work}")
endif()

# An entry from an earlier configuration, for example with Conan's Z3, must not take precedence.
set(Z3_DIR
    "${FORMALRNM_Z3_PREFIX}/lib/cmake/z3"
    CACHE PATH "CMake package of Z3" FORCE)
