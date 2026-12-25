# Helpers to compile inline SystemVerilog, shared with the oracles and audits below tests/.
add_library(frontend_testing INTERFACE)
add_library(formalrnm::frontend_testing ALIAS frontend_testing)
target_include_directories(frontend_testing INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(frontend_testing INTERFACE formalrnm::frontendlib Catch2::Catch2)

add_executable(
  frontendlib_tests
  convert_aggregate_test.cpp
  convert_function_test.cpp
  convert_reject_test.cpp
  convert_reset_test.cpp
  convert_sva_test.cpp
  convert_test.cpp
  delay_test.cpp
  frontend_test.cpp)
target_link_libraries(frontendlib_tests PRIVATE formalrnm::frontend_testing
                                                Catch2::Catch2WithMain)
target_include_directories(frontendlib_tests PRIVATE ../context)
target_compile_definitions(
  frontendlib_tests PRIVATE FORMALRNM_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples")
formalrnm_apply_warnings(frontendlib_tests)

add_test(NAME "unit: frontend" COMMAND frontendlib_tests "[frontend]")
add_test(NAME "unit: convert" COMMAND frontendlib_tests "[convert]")
