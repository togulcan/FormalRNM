# FindZ3Lib.cmake
#
# Locates the Z3 SMT solver (C and C++ API) and exposes a single imported
# target, `formalrnm::z3`, regardless of how Z3 was installed:
#
#   1. Z3's own CMake package (`Z3Config.cmake`, from BuildZ3.cmake or shipped
#      by `libz3-dev` on recent Debian/Ubuntu, Homebrew, vcpkg, conda, ...).
#   2. A plain header + library search. Honors `Z3_ROOT` (CMake or environment
#      variable), which makes it easy to point at e.g. the `z3-solver` Python
#      wheel layout (`<site-packages>/z3/{include,lib}`).
#
# Result variables: Z3Lib_FOUND, Z3Lib_INCLUDE_DIR, Z3Lib_LIBRARY

include(FindPackageHandleStandardArgs)

function(_z3lib_check_version version)
  if(version AND version VERSION_LESS 5.0.0)
    message(WARNING "Z3 ${version} can crash in proofs with the Spacer engine; use 5.0.0 or later")
  endif()
endfunction()

if(TARGET formalrnm::z3)
  set(Z3Lib_FOUND TRUE)
  return()
endif()

# --- Strategy 1: upstream CMake config package ------------------------------
find_package(Z3 CONFIG QUIET)
if(Z3_FOUND AND TARGET z3::libz3)
  add_library(formalrnm::z3 INTERFACE IMPORTED GLOBAL)
  target_link_libraries(formalrnm::z3 INTERFACE z3::libz3)
  get_target_property(_z3_inc z3::libz3 INTERFACE_INCLUDE_DIRECTORIES)
  set(Z3Lib_INCLUDE_DIR "${_z3_inc}")
  set(Z3Lib_LIBRARY z3::libz3)
  set(_z3_ver "${Z3_VERSION_STRING}")
  if(NOT _z3_ver)
    set(_z3_ver "${Z3_VERSION}")
  endif()
  message(STATUS "Z3: using CMake package ${_z3_ver} (${Z3_DIR})")
  _z3lib_check_version("${_z3_ver}")
  find_package_handle_standard_args(Z3Lib REQUIRED_VARS Z3Lib_LIBRARY)
  return()
endif()

# --- Strategy 2: manual search ----------------------------------------------
set(_z3_hints ${Z3_ROOT} $ENV{Z3_ROOT})

find_path(
  Z3Lib_INCLUDE_DIR
  NAMES z3++.h
  HINTS ${_z3_hints}
  PATH_SUFFIXES include include/z3 z3/include)

find_library(
  Z3Lib_LIBRARY
  NAMES z3 libz3
  HINTS ${_z3_hints}
  PATH_SUFFIXES lib lib64 bin z3/lib)

find_package_handle_standard_args(Z3Lib REQUIRED_VARS Z3Lib_LIBRARY
                                                      Z3Lib_INCLUDE_DIR)

if(Z3Lib_FOUND)
  add_library(formalrnm::z3 UNKNOWN IMPORTED GLOBAL)
  set_target_properties(
    formalrnm::z3
    PROPERTIES IMPORTED_LOCATION "${Z3Lib_LIBRARY}"
               INTERFACE_INCLUDE_DIRECTORIES "${Z3Lib_INCLUDE_DIR}")
  message(STATUS "Z3: using ${Z3Lib_LIBRARY}")
  if(EXISTS "${Z3Lib_INCLUDE_DIR}/z3_version.h")
    file(STRINGS "${Z3Lib_INCLUDE_DIR}/z3_version.h" _z3_lines REGEX "Z3_(MAJOR|MINOR)_VERSION")
    string(REGEX REPLACE ".*MAJOR_VERSION +([0-9]+).*MINOR_VERSION +([0-9]+).*" "\\1.\\2" _z3_ver
                         "${_z3_lines}")
    _z3lib_check_version("${_z3_ver}")
  endif()
endif()

mark_as_advanced(Z3Lib_INCLUDE_DIR Z3Lib_LIBRARY)
