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
target_link_libraries(e2e_regression_tests PRIVATE formalrnm::exportlib
                                                  formalrnm::frontendlib
                                                   formalrnm::proverlib
                                                   Catch2::Catch2WithMain)
target_compile_definitions(e2e_regression_tests PRIVATE ${FORMALRNM_TEST_DEFS})
formalrnm_apply_warnings(e2e_regression_tests)
add_test(NAME "regression: e2e" COMMAND e2e_regression_tests "[e2e]")

# --- Independent Z3-free trace replay, COI/engine & vacuity audit -----------
add_executable(
  verification_audit_tests
  audit/audit_designs.cpp
  audit/expression_audit_test.cpp
  audit/semantics_audit_test.cpp
  audit/spacer_audit_test.cpp
  audit/trace_replay_audit_test.cpp)
target_link_libraries(verification_audit_tests PRIVATE formalrnm::frontend_testing
                                                       formalrnm::proverlib
                                                       Catch2::Catch2WithMain)
target_compile_definitions(verification_audit_tests PRIVATE ${FORMALRNM_TEST_DEFS})
formalrnm_apply_warnings(verification_audit_tests)
add_test(NAME "audit: trace replay and cross-checks"
         COMMAND verification_audit_tests "[audit]~[spacer]~[oracle]~[semantics]~[vacuity]")
add_test(NAME "audit: vacuity sweep" COMMAND verification_audit_tests "[vacuity]")
add_test(NAME "audit: language semantics"
         COMMAND verification_audit_tests "[oracle],[semantics]")
add_test(NAME "audit: spacer" COMMAND verification_audit_tests "[spacer]")
# Z3 is built without frame pointers, so ASan's fast unwinder stops at `memory::allocate` and the
# LeakSanitizer suppression in spacer_audit_test.cpp could not match the leaking function.
# The slow unwinder is affordable only with few frames, and not for the other audit tests.
# It also uses up some of the frames itself: with malloc_context_size=5, GCC 15 records only 3.
set_tests_properties("audit: spacer" PROPERTIES ENVIRONMENT_MODIFICATION
    "ASAN_OPTIONS=string_append::fast_unwind_on_malloc=0:malloc_context_size=10")

# --- Proof engines against exhaustive explicit-state search ------------------
add_executable(engine_oracle_tests engine_oracle_test.cpp)
target_link_libraries(engine_oracle_tests PRIVATE formalrnm::exportlib
                                                 formalrnm::proverlib
                                                  Catch2::Catch2WithMain)
formalrnm_apply_warnings(engine_oracle_tests)
add_test(NAME "oracle: BMC and k-induction vs exhaustive search"
         COMMAND engine_oracle_tests "[bounded]")
add_test(NAME "oracle: Spacer vs exhaustive search"
         COMMAND engine_oracle_tests "[spacer]")

# --- Multi-clock mode against waveform oracles and single-clock mode ---------
add_executable(multiclock_oracle_tests multiclock_oracle_test.cpp)
target_link_libraries(multiclock_oracle_tests PRIVATE formalrnm::frontend_testing
                                                      formalrnm::proverlib
                                                      Catch2::Catch2WithMain)
target_compile_definitions(multiclock_oracle_tests PRIVATE ${FORMALRNM_TEST_DEFS})
formalrnm_apply_warnings(multiclock_oracle_tests)
add_test(NAME "oracle: multi-clock assertions" COMMAND multiclock_oracle_tests "[oracle]")
add_test(NAME "oracle: clock mode agreement" COMMAND multiclock_oracle_tests "[modes]")

# --- Floating-point replay against slang's constant evaluation ---------------
add_executable(float_replay_oracle_tests float_replay_oracle_test.cpp)
target_link_libraries(float_replay_oracle_tests PRIVATE formalrnm::frontend_testing
                                                        formalrnm::replaylib
                                                        Catch2::Catch2WithMain)
formalrnm_apply_warnings(float_replay_oracle_tests)
add_test(NAME "oracle: floating-point replay" COMMAND float_replay_oracle_tests)

# --- SVA operators and sequences against evaluation attempts on waveforms ----
add_executable(sva_oracle_tests sva_oracle_test.cpp)
target_link_libraries(sva_oracle_tests PRIVATE formalrnm::frontend_testing
                                               formalrnm::proverlib
                                               Catch2::Catch2WithMain)
formalrnm_apply_warnings(sva_oracle_tests)
add_test(NAME "oracle: SVA properties" COMMAND sva_oracle_tests)

# --- Real arithmetic over multiplexers against exact rational values ---------
add_executable(real_mux_oracle_tests real_mux_oracle_test.cpp)
target_link_libraries(real_mux_oracle_tests PRIVATE formalrnm::frontend_testing
                                                    formalrnm::proverlib
                                                    Catch2::Catch2WithMain)
formalrnm_apply_warnings(real_mux_oracle_tests)
add_test(NAME "oracle: real multiplexers" COMMAND real_mux_oracle_tests)

# --- Search with proven cycles against known failures and exact enumeration ---
add_executable(proven_cycles_tests proven_cycles_test.cpp)
target_link_libraries(proven_cycles_tests PRIVATE formalrnm::frontend_testing
                                                  formalrnm::proverlib
                                                  Catch2::Catch2WithMain)
formalrnm_apply_warnings(proven_cycles_tests)
add_test(NAME "oracle: proven cycles"
         COMMAND proven_cycles_tests "[proven_cycles]~[kinduction]~[oracle]")
add_test(NAME "oracle: proven cycles in k-induction"
         COMMAND proven_cycles_tests "[kinduction]")
add_test(NAME "oracle: nonlinear systems" COMMAND proven_cycles_tests "[oracle]")
# For the LeakSanitizer suppression in proven_cycles_test.cpp; see "audit: spacer".
set_tests_properties(
  "oracle: proven cycles" "oracle: proven cycles in k-induction" "oracle: nonlinear systems"
  PROPERTIES ENVIRONMENT_MODIFICATION
             "ASAN_OPTIONS=string_append::fast_unwind_on_malloc=0:malloc_context_size=10")

# --- Traces with irrational numbers -------------------------------------------
add_executable(irrational_trace_tests irrational_trace_test.cpp)
target_link_libraries(irrational_trace_tests PRIVATE formalrnm::frontend_testing
                                                     formalrnm::proverlib
                                                     formalrnm::replaylib
                                                     Catch2::Catch2WithMain)
formalrnm_apply_warnings(irrational_trace_tests)
add_test(NAME "oracle: irrational traces" COMMAND irrational_trace_tests)

# --- IR simplifier: rewritten terms are proven equal to the originals ---------
add_executable(simplify_oracle_tests simplify_oracle_test.cpp)
target_link_libraries(simplify_oracle_tests PRIVATE formalrnm::proverlib
                                                    Catch2::Catch2WithMain)
formalrnm_apply_warnings(simplify_oracle_tests)
add_test(NAME "oracle: IR simplifier" COMMAND simplify_oracle_tests)

# --- Stress test: random designs and assertions with known verdicts ----------
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  set(_stress_args --formalrnm "$<TARGET_FILE:formalrnm>" --jobs 4)
  find_program(IVERILOG_EXECUTABLE iverilog)
  find_program(VVP_EXECUTABLE vvp)
  if(IVERILOG_EXECUTABLE AND VVP_EXECUTABLE)
    list(APPEND _stress_args --iverilog "${IVERILOG_EXECUTABLE}" --vvp "${VVP_EXECUTABLE}")
  endif()
  foreach(_kind rtl sva many)
    add_test(NAME "stress: ${_kind}"
             COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/stress/fuzz.py"
                     ${_stress_args} --kind ${_kind})
    set_tests_properties("stress: ${_kind}" PROPERTIES LABELS "stress" PROCESSORS 4 TIMEOUT 600)
  endforeach()

  # --- Processes with delays against Icarus -----------------------------------
  if(IVERILOG_EXECUTABLE AND VVP_EXECUTABLE)
    add_test(NAME "cosim: delays"
             COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/cosim/delays.py"
                     --formalrnm "$<TARGET_FILE:formalrnm>" --jobs 4
                     --iverilog "${IVERILOG_EXECUTABLE}" --vvp "${VVP_EXECUTABLE}")
    set_tests_properties("cosim: delays" PROPERTIES LABELS "cosim" PROCESSORS 4 TIMEOUT 600)
  endif()
endif()

if(FORMALRNM_ENABLE_TCL)
  add_subdirectory(regression)

  # --- Published designs of other projects, with bound checkers ---------------
  foreach(_design dragonphy opentitan_adc opentitan_adc_ctrl opentitan_adc_ctrl_ip sar_adc)
    add_test(NAME "design: ${_design}"
             COMMAND $<TARGET_FILE:formalrnm> "${CMAKE_CURRENT_SOURCE_DIR}/${_design}/verify.tcl")
    set_tests_properties("design: ${_design}" PROPERTIES LABELS "design" TIMEOUT 900)
  endforeach()
  # Proves properties in parallel (`set_jobs 4`).
  set_tests_properties("design: opentitan_adc_ctrl_ip" PROPERTIES PROCESSORS 4)
endif()
