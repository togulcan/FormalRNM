add_executable(tcllib_tests tcl_test.cpp tcl_commands_test.cpp)
target_link_libraries(tcllib_tests PRIVATE formalrnm::tcllib
                                           Catch2::Catch2WithMain)
target_compile_definitions(
  tcllib_tests
  PRIVATE FORMALRNM_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples"
          FORMALRNM_DESIGNS_DIR="${PROJECT_SOURCE_DIR}/tests/regression/designs")
formalrnm_apply_warnings(tcllib_tests)

add_test(NAME "unit: tcl" COMMAND tcllib_tests "[tcl]~[e2e]")
add_test(NAME "regression: tcl e2e" COMMAND tcllib_tests "[e2e]")
