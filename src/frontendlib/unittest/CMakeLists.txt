add_executable(frontendlib_tests frontend_test.cpp convert_test.cpp)
target_link_libraries(frontendlib_tests PRIVATE formalrnm::frontendlib
                                                Catch2::Catch2WithMain)
target_compile_definitions(
  frontendlib_tests PRIVATE FORMALRNM_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples")
formalrnm_apply_warnings(frontendlib_tests)

add_test(NAME "unit: frontend" COMMAND frontendlib_tests "[frontend]")
add_test(NAME "unit: convert" COMMAND frontendlib_tests "[convert]")
