add_executable(reportlib_tests report_test.cpp vcd_test.cpp)
target_link_libraries(reportlib_tests PRIVATE formalrnm::reportlib
                                             Catch2::Catch2WithMain)
formalrnm_apply_warnings(reportlib_tests)

add_test(NAME "unit: report" COMMAND reportlib_tests "[report]")
add_test(NAME "unit: vcd" COMMAND reportlib_tests "[vcd]")
