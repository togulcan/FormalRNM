# tcllib: Tcl scripting and interactive REPL shell bound to Session.
add_library(
  tcllib STATIC
  tcl_shell.cpp
  tcl_design_commands.cpp
  tcl_prover_commands.cpp
  tcl_utility_commands.cpp)
add_library(formalrnm::tcllib ALIAS tcllib)

target_include_directories(
  tcllib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(tcllib PUBLIC formalrnm::sessionlib)
if(FORMALRNM_ENABLE_TCL)
  target_link_libraries(tcllib PRIVATE formalrnm::tcl)
  target_compile_definitions(tcllib PUBLIC FORMALRNM_HAS_TCL=1)
endif()
target_compile_features(tcllib PUBLIC cxx_std_20)
formalrnm_apply_warnings(tcllib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
