# Cross-cutting toolchain smoke tests and end-to-end regressions.
# Per-library unit tests live under src/<lib>/unittest/ and python/unittest/.

set(FORMALRNM_TEST_DEFS
    FORMALRNM_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples"
    FORMALRNM_REGRESSION_DESIGNS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/regression/designs"
    FORMALRNM_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

# --- Toolchain smoke test: slang + Z3 work at all ---------------------------
add_executable(smoke_test smoke_test.cpp)
target_link_libraries(smoke_test PRIVATE slang::slang formalrnm::z3
                                         Catch2::Catch2WithMain)
target_compile_definitions(smoke_test PRIVATE ${FORMALRNM_TEST_DEFS})
formalrnm_apply_warnings(smoke_test)
add_test(NAME "smoke: slang + z3" COMMAND smoke_test)

# --- End-to-end regression suite across examples/ ---------------------------
add_executable(e2e_regression_tests e2e_regression_test.cpp)
target_link_libraries(e2e_regression_tests PRIVATE formalrnm::frontendlib
                                                   formalrnm::proverlib
                                                   Catch2::Catch2WithMain)
target_compile_definitions(e2e_regression_tests PRIVATE ${FORMALRNM_TEST_DEFS})
formalrnm_apply_warnings(e2e_regression_tests)
add_test(NAME "regression: e2e" COMMAND e2e_regression_tests "[e2e]")

# --- Independent Z3-free trace replay, COI/engine & vacuity audit -----------
add_executable(verification_audit_tests verification_audit_test.cpp)
target_link_libraries(verification_audit_tests PRIVATE formalrnm::frontendlib
                                                       formalrnm::proverlib
                                                       Catch2::Catch2WithMain)
target_compile_definitions(verification_audit_tests PRIVATE ${FORMALRNM_TEST_DEFS})
formalrnm_apply_warnings(verification_audit_tests)
add_test(NAME "audit: trace replay and cross-checks"
         COMMAND verification_audit_tests "[audit]~[spacer]")
add_test(NAME "audit: spacer" COMMAND verification_audit_tests "[spacer]")

if(FORMALRNM_ENABLE_TCL)
  add_subdirectory(regression)
endif()
