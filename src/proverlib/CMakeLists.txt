# proverlib: Formal verification engines backed by Z3 (BMC, unbounded k-Induction, Spacer, cover
# witnesses, vacuity checking).
add_library(
  proverlib STATIC
  encoding/cex_extractor.cpp
  encoding/real_int_bridge.cpp
  encoding/trace_lifter.cpp
  encoding/z3_encoder.cpp
  encoding/z3_ops.cpp
  engines/bmc_engine.cpp
  engines/kinduction_engine.cpp
  engines/model_checker.cpp
  engines/spacer_engine.cpp
  engines/spacer_solver.cpp
  search/property_search.cpp
  search/property_target.cpp
  search/solver_limits.cpp
  search/trigger_tracker.cpp
  search/unrolling_session.cpp
  vacuity/consistency.cpp
  vacuity/vacuity.cpp)
add_library(formalrnm::proverlib ALIAS proverlib)

target_include_directories(
  proverlib
  PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  PRIVATE encoding engines search)
target_link_libraries(proverlib PUBLIC formalrnm::irlib formalrnm::transformlib
                                       formalrnm::reportlib formalrnm::z3
                                PRIVATE formalrnm::exportlib formalrnm::supportlib)
target_compile_features(proverlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(proverlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
