# tcllib: Tcl scripting and interactive REPL shell bound to Session.
add_library(
  tcllib STATIC
  tcl_args.cpp
  tcl_command.cpp
  tcl_shell.cpp
  commands/check_commands.cpp
  commands/design_commands.cpp
  commands/export_commands.cpp
  commands/option_commands.cpp
  commands/utility_commands.cpp)
add_library(formalrnm::tcllib ALIAS tcllib)

target_include_directories(
  tcllib
  PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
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
