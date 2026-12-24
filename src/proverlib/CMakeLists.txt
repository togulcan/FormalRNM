# proverlib: Formal verification engines (COI pruning, BMC, unbounded k-Induction, Spacer,
# cover witnesses, vacuity checking), report formatting, and VCD writer, backed by Z3.
add_library(
  proverlib STATIC
  coi.cpp
  z3_encoder.cpp
  cex_extractor.cpp
  unrolling_session.cpp
  vacuity.cpp
  bmc_engine.cpp
  kinduction_engine.cpp
  spacer_engine.cpp
  model_checker.cpp
  report.cpp
  report_formatter.cpp
  smt_exporter.cpp
  vcd.cpp)
add_library(formalrnm::proverlib ALIAS proverlib)

target_include_directories(
  proverlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(proverlib PUBLIC formalrnm::irlib formalrnm::z3)
target_compile_features(proverlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(proverlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
