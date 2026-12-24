add_executable(irlib_tests ir_printer_test.cpp ir_test.cpp)
target_link_libraries(irlib_tests PRIVATE formalrnm::irlib
                                          Catch2::Catch2WithMain)
formalrnm_apply_warnings(irlib_tests)

add_test(NAME "unit: ir" COMMAND irlib_tests "[ir]")
