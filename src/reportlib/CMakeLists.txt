# reportlib: Verification results and traces: data types, text formatting, and VCD.
add_library(
  reportlib STATIC
  report.cpp
  report_formatter.cpp
  trace.cpp
  vcd.cpp)
add_library(formalrnm::reportlib ALIAS reportlib)

target_include_directories(
  reportlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(reportlib PUBLIC formalrnm::irlib)
target_compile_features(reportlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(reportlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
