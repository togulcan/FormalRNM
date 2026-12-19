# Tcl-driven mixed-signal regression suite.
# Each numbered *.tcl file is registered as an independent CTest entry
# invoking `formalrnm <script.tcl>`.

file(
  GLOB _tcl_regressions
  LIST_DIRECTORIES FALSE
  CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/[0-9][0-9]_*.tcl")
list(SORT _tcl_regressions)

foreach(_script ${_tcl_regressions})
  get_filename_component(_name "${_script}" NAME_WE)
  add_test(NAME "tcl-regression: ${_name}" COMMAND $<TARGET_FILE:formalrnm>
                                                   "${_script}")
endforeach()
