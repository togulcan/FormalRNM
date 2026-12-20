# Tcl-driven mixed-signal regression suite organized by category subdirectory
# (frontend/, arithmetic/, analog_ams/, prover/, cover_vacuity/, sv_language/).
# Each <category>/<name>.tcl script is registered as an independent CTest entry
# named `tcl-regression: <category>/<name>` with labels `tcl-regression;<category>`.

file(
  GLOB _tcl_regressions
  LIST_DIRECTORIES FALSE
  CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*/*.tcl")
list(SORT _tcl_regressions)

foreach(_script ${_tcl_regressions})
  get_filename_component(_dir "${_script}" DIRECTORY)
  get_filename_component(_category "${_dir}" NAME)
  get_filename_component(_name "${_script}" NAME_WE)
  set(_test_name "tcl-regression: ${_category}/${_name}")
  add_test(NAME "${_test_name}" COMMAND $<TARGET_FILE:formalrnm> "${_script}")
  set_tests_properties("${_test_name}" PROPERTIES LABELS
                                                  "tcl-regression;${_category}")
endforeach()
