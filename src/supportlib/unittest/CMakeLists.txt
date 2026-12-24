add_executable(supportlib_tests support_test.cpp)
target_link_libraries(supportlib_tests PRIVATE formalrnm::supportlib Catch2::Catch2WithMain)
formalrnm_apply_warnings(supportlib_tests)

add_test(NAME "unit: support" COMMAND supportlib_tests "[support]")
