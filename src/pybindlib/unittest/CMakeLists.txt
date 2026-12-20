add_test(
  NAME "python: bindings"
  COMMAND Python::Interpreter -m unittest discover -s
          "${CMAKE_CURRENT_SOURCE_DIR}" -v)

set(_py_test_env
    "PYTHONPATH=${CMAKE_BINARY_DIR}/python"
    "FORMALRNM_EXAMPLES_DIR=${PROJECT_SOURCE_DIR}/examples")

# When the C++ extension is instrumented with ASan, the uninstrumented Python
# interpreter requires libasan (and libstdc++ for __cxa_throw interception) to
# be preloaded before importing `_formalrnm`.
if(UNIX AND NOT APPLE AND (CMAKE_CXX_FLAGS MATCHES "fsanitize=address"
                           OR CMAKE_SHARED_LINKER_FLAGS MATCHES "fsanitize=address"))
  execute_process(
    COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libasan.so
    OUTPUT_STRIP_TRAILING_WHITESPACE
    OUTPUT_VARIABLE _asan_lib)
  execute_process(
    COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libstdc++.so.6
    OUTPUT_STRIP_TRAILING_WHITESPACE
    OUTPUT_VARIABLE _stdcxx_lib)
  set(_preload_list "")
  if(EXISTS "${_asan_lib}")
    list(APPEND _preload_list "${_asan_lib}")
  endif()
  if(EXISTS "${_stdcxx_lib}")
    list(APPEND _preload_list "${_stdcxx_lib}")
  endif()
  if(_preload_list)
    string(JOIN ":" _ld_preload ${_preload_list})
    list(APPEND _py_test_env "LD_PRELOAD=${_ld_preload}")
    # CPython intentionally retains internal memory pools at process exit.
    list(APPEND _py_test_env "ASAN_OPTIONS=detect_leaks=0")
  endif()
endif()

set_tests_properties("python: bindings" PROPERTIES ENVIRONMENT "${_py_test_env}")
