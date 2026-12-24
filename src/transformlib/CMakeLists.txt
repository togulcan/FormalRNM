# transformlib: IR -> IR passes (simplification, cone-of-influence pruning, signal removal).
add_library(
  transformlib STATIC
  coi.cpp
  signal_pruning.cpp
  simplify/arithmetic_rules.cpp
  simplify/bitwise_rules.cpp
  simplify/compare_rules.cpp
  simplify/logic_rules.cpp
  simplify/simplifier.cpp
  simplify/width_rules.cpp)
add_library(formalrnm::transformlib ALIAS transformlib)

target_include_directories(
  transformlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(transformlib PUBLIC formalrnm::irlib)
target_compile_features(transformlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(transformlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
