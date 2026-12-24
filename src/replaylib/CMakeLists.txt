# replaylib: Replay of traces with 64-bit floating-point numbers, as a simulator computes.
add_library(replaylib STATIC float_evaluator.cpp float_replay.cpp)
add_library(formalrnm::replaylib ALIAS replaylib)

target_include_directories(
  replaylib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(replaylib PUBLIC formalrnm::irlib formalrnm::reportlib
                                PRIVATE formalrnm::transformlib)
target_compile_features(replaylib PUBLIC cxx_std_20)
formalrnm_apply_warnings(replaylib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
