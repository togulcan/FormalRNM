add_executable(sessionlib_tests session_test.cpp job_config_test.cpp)
target_link_libraries(sessionlib_tests PRIVATE formalrnm::sessionlib
                                               Catch2::Catch2WithMain)
target_compile_definitions(
  sessionlib_tests
  PRIVATE FORMALRNM_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples"
          FORMALRNM_DESIGNS_DIR="${PROJECT_SOURCE_DIR}/tests/regression/designs")
formalrnm_apply_warnings(sessionlib_tests)

add_test(NAME "unit: session" COMMAND sessionlib_tests "[session]~[e2e]")
add_test(NAME "regression: session e2e" COMMAND sessionlib_tests "[e2e]")
