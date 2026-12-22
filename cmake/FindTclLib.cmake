# FindTclLib.cmake
#
# Locates the Tcl C library (`tcl.h` and `libtcl*`) and exposes a single
# imported target `formalrnm::tcl`.
#
# Honors `TCL_ROOT` (CMake cache variable or environment variable), making it
# easy to point at a local Tcl prefix (e.g. Homebrew, Conda, or `.tools/tcl`),
# while also discovering system `tcl-dev` packages on Linux/macOS.
#
# Result variables: TclLib_FOUND, TclLib_INCLUDE_DIR, TclLib_LIBRARY

include(FindPackageHandleStandardArgs)

if(TARGET formalrnm::tcl)
  set(TclLib_FOUND TRUE)
  return()
endif()

# --- Strategy 1: Conan / upstream CMake config package (target tcl::tcl) ----
find_package(TCL CONFIG QUIET)
if(TCL_FOUND AND TARGET tcl::tcl)
  add_library(formalrnm::tcl INTERFACE IMPORTED GLOBAL)
  target_link_libraries(formalrnm::tcl INTERFACE tcl::tcl)
  set(TclLib_LIBRARY tcl::tcl)
  message(STATUS "Tcl: using CMake package ${TCL_VERSION} (${TCL_DIR})")
  find_package_handle_standard_args(TclLib REQUIRED_VARS TclLib_LIBRARY)
  return()
endif()

# --- Strategy 2: manual search / built-in FindTCL fallback ------------------
set(_tcl_hints ${TCL_ROOT} $ENV{TCL_ROOT})

find_path(
  TclLib_INCLUDE_DIR
  NAMES tcl.h
  HINTS ${_tcl_hints}
  PATH_SUFFIXES include include/tcl include/tcl8.6 include/tcl9.0 include/tcl8.5)

find_library(
  TclLib_LIBRARY
  NAMES tcl9.0 tcl8.6 tcl8.5 tcl tcl90 tcl86 tcl85
  HINTS ${_tcl_hints}
  PATH_SUFFIXES lib lib64)

if(NOT TclLib_INCLUDE_DIR OR NOT TclLib_LIBRARY)
  # Fallback to CMake's built-in FindTCL module.
  find_package(TCL QUIET)
  if(TCL_FOUND)
    if(NOT TclLib_INCLUDE_DIR AND TCL_INCLUDE_PATH)
      set(TclLib_INCLUDE_DIR "${TCL_INCLUDE_PATH}")
    endif()
    if(NOT TclLib_LIBRARY AND TCL_LIBRARY)
      set(TclLib_LIBRARY "${TCL_LIBRARY}")
    endif()
  endif()
endif()

find_package_handle_standard_args(TclLib REQUIRED_VARS TclLib_LIBRARY
                                                       TclLib_INCLUDE_DIR)

if(TclLib_FOUND)
  add_library(formalrnm::tcl UNKNOWN IMPORTED GLOBAL)
  set_target_properties(
    formalrnm::tcl
    PROPERTIES IMPORTED_LOCATION "${TclLib_LIBRARY}"
               INTERFACE_INCLUDE_DIRECTORIES "${TclLib_INCLUDE_DIR}")
  message(STATUS "Tcl: using ${TclLib_LIBRARY} (headers: ${TclLib_INCLUDE_DIR})")
endif()

mark_as_advanced(TclLib_INCLUDE_DIR TclLib_LIBRARY)
