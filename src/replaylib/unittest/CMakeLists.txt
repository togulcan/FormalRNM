add_executable(replaylib_tests float_evaluator_test.cpp float_replay_test.cpp)
target_link_libraries(replaylib_tests PRIVATE formalrnm::replaylib
                                              Catch2::Catch2WithMain)
formalrnm_apply_warnings(replaylib_tests)

add_test(NAME "unit: replay" COMMAND replaylib_tests)
