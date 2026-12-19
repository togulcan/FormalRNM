add_test(
  NAME "python: bindings"
  COMMAND Python::Interpreter -m unittest discover -s
          "${CMAKE_CURRENT_SOURCE_DIR}" -v)
set_tests_properties(
  "python: bindings"
  PROPERTIES
    ENVIRONMENT
    "PYTHONPATH=${CMAKE_BINARY_DIR}/python;FORMALRNM_EXAMPLES_DIR=${PROJECT_SOURCE_DIR}/examples"
)
