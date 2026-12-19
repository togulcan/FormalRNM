add_executable(proverlib_tests bmc_test.cpp vcd_test.cpp)
target_link_libraries(proverlib_tests PRIVATE formalrnm::proverlib
                                              Catch2::Catch2WithMain)
formalrnm_apply_warnings(proverlib_tests)

add_test(NAME "unit: bmc" COMMAND proverlib_tests "[bmc]")
add_test(NAME "unit: vcd" COMMAND proverlib_tests "[vcd]")
