add_executable(clilib_tests cli_test.cpp cli_options_test.cpp)
target_link_libraries(clilib_tests PRIVATE formalrnm::clilib
                                           Catch2::Catch2WithMain)
target_compile_definitions(
  clilib_tests
  PRIVATE FORMALRNM_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples"
          FORMALRNM_DESIGNS_DIR="${PROJECT_SOURCE_DIR}/tests/regression/designs")
formalrnm_apply_warnings(clilib_tests)

add_test(NAME "unit: cli" COMMAND clilib_tests "[cli]~[e2e]")
add_test(NAME "regression: cli e2e" COMMAND clilib_tests "[e2e]")
