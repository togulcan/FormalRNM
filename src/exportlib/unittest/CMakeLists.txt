# The round-trip tests solve the exported scripts and compare with the prover's verdicts.
add_executable(exportlib_tests smt_exporter_test.cpp)
target_link_libraries(exportlib_tests PRIVATE formalrnm::exportlib formalrnm::proverlib
                                             Catch2::Catch2WithMain)
formalrnm_apply_warnings(exportlib_tests)

add_test(NAME "unit: smt_export" COMMAND exportlib_tests)
