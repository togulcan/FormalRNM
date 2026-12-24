# pybindlib: Python bindings for FormalRNM built with nanobind.
find_package(
  Python 3.10 REQUIRED
  COMPONENTS Interpreter Development.Module)

# Locate nanobind: check installed Python package -> CMake package -> FetchContent.
execute_process(
  COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
  OUTPUT_STRIP_TRAILING_WHITESPACE
  OUTPUT_VARIABLE _nanobind_cmake_dir
  RESULT_VARIABLE _nanobind_py_res
  ERROR_QUIET)
if(_nanobind_py_res EQUAL 0 AND EXISTS "${_nanobind_cmake_dir}")
  list(APPEND CMAKE_PREFIX_PATH "${_nanobind_cmake_dir}")
endif()

find_package(nanobind CONFIG QUIET)
if(NOT nanobind_FOUND OR NOT COMMAND nanobind_add_module)
  set(FORMALRNM_NANOBIND_VERSION
      "v3.1.0"
      CACHE STRING "nanobind git tag to fetch when not installed")
  message(
    STATUS "nanobind: fetching ${FORMALRNM_NANOBIND_VERSION} via FetchContent")
  FetchContent_Declare(
    nanobind
    GIT_REPOSITORY https://github.com/wjakob/nanobind.git
    GIT_TAG ${FORMALRNM_NANOBIND_VERSION}
    GIT_SHALLOW ON
    GIT_SUBMODULES "ext/robin_map"
    SYSTEM)
  FetchContent_MakeAvailable(nanobind)
endif()

nanobind_add_module(_formalrnm NB_STATIC bindings.cpp bind_ir.cpp bind_job.cpp
                    bind_prover.cpp bind_session.cpp)
target_link_libraries(_formalrnm PRIVATE formalrnm::sessionlib)
target_compile_definitions(_formalrnm
                           PRIVATE FORMALRNM_VERSION="${PROJECT_VERSION}")
formalrnm_apply_warnings(_formalrnm)

# Stage the extension and Python package together in build/python/formalrnm/
# so `PYTHONPATH=build/python python3 -c "import formalrnm"` works immediately.
set(_py_pkg_out "${CMAKE_BINARY_DIR}/python/formalrnm")
set_target_properties(
  _formalrnm PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${_py_pkg_out}"
                        RUNTIME_OUTPUT_DIRECTORY "${_py_pkg_out}")

configure_file("${CMAKE_CURRENT_SOURCE_DIR}/formalrnm/__init__.py"
               "${_py_pkg_out}/__init__.py" COPYONLY)

# Install rules for scikit-build-core / `pip install .`
install(TARGETS _formalrnm LIBRARY DESTINATION formalrnm)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/formalrnm/__init__.py"
        DESTINATION formalrnm)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
