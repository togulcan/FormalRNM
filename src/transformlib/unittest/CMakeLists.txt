add_executable(transformlib_tests ir_simplify_test.cpp)
target_link_libraries(transformlib_tests PRIVATE formalrnm::transformlib
                                                Catch2::Catch2WithMain)
formalrnm_apply_warnings(transformlib_tests)

add_test(NAME "unit: simplify" COMMAND transformlib_tests)
