# ---------------------------------------------------------------------------
# Dependency: Catch2 v3
# ---------------------------------------------------------------------------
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
include(Catch)

set(FORMALRNM_TEST_DEFS
    FORMALRNM_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples"
    FORMALRNM_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

# --- Toolchain smoke test: slang + Z3 work at all ---------------------------
add_executable(smoke_test smoke_test.cpp)
target_link_libraries(smoke_test PRIVATE slang::slang formalrnm::z3
                                         Catch2::Catch2WithMain)
target_compile_definitions(smoke_test PRIVATE ${FORMALRNM_TEST_DEFS})
add_test(NAME "smoke: slang + z3" COMMAND smoke_test)

# --- Unit + regression test suite (TDD) -------------------------------------
# Filter by Catch2 tag during TDD, e.g.:
#   ./build/tests/formalrnm_tests "[frontend]"
#   ./build/tests/formalrnm_tests "[ir]"
#   ./build/tests/formalrnm_tests "[lower]"
#   ./build/tests/formalrnm_tests "[bmc]"
#   ./build/tests/formalrnm_tests "[vcd]"
#   ./build/tests/formalrnm_tests "[e2e]"
add_executable(
  formalrnm_tests
  frontend_test.cpp
  ir_test.cpp
  lower_test.cpp
  bmc_test.cpp
  vcd_test.cpp
  e2e_regression_test.cpp)
target_link_libraries(formalrnm_tests PRIVATE formalrnm::core
                                              Catch2::Catch2WithMain)
target_compile_definitions(formalrnm_tests PRIVATE ${FORMALRNM_TEST_DEFS})

add_test(NAME "unit: frontend" COMMAND formalrnm_tests "[frontend]")
add_test(NAME "unit: ir" COMMAND formalrnm_tests "[ir]")
add_test(NAME "unit: lower" COMMAND formalrnm_tests "[lower]")
add_test(NAME "unit: bmc" COMMAND formalrnm_tests "[bmc]")
add_test(NAME "unit: vcd" COMMAND formalrnm_tests "[vcd]")
add_test(NAME "regression: e2e" COMMAND formalrnm_tests "[e2e]")
