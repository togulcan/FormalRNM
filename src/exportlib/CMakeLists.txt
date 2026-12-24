# exportlib: Solver-independent export of transition systems (SMT-LIB2 BMC, VMT, CHC).
add_library(
  exportlib STATIC
  bmc_writer.cpp
  chc_writer.cpp
  export_problem.cpp
  expr_emitter.cpp
  logic_detector.cpp
  smt_exporter.cpp
  smt_writer.cpp
  smtlib_text.cpp
  vmt_writer.cpp
  wire_order.cpp)
add_library(formalrnm::exportlib ALIAS exportlib)

target_include_directories(
  exportlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(exportlib PUBLIC formalrnm::irlib formalrnm::transformlib)
target_compile_features(exportlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(exportlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
