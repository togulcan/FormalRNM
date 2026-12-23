# frontendlib: SystemVerilog frontend (slang) and AST -> IR conversion.
add_library(
  frontendlib STATIC
  frontend.cpp
  type_converter.cpp
  convert_context.cpp
  expr_converter.cpp
  assertion_converter.cpp
  stmt_converter.cpp
  symbol_converter.cpp
  multi_clock.cpp
  convert.cpp)
add_library(formalrnm::frontendlib ALIAS frontendlib)

target_include_directories(
  frontendlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(frontendlib PUBLIC formalrnm::irlib slang::slang)
target_compile_features(frontendlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(frontendlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
