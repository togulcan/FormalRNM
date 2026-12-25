# frontendlib: SystemVerilog frontend (slang) and AST -> IR conversion.
add_library(
  frontendlib STATIC
  convert.cpp
  frontend.cpp
  assertion/assertion_converter.cpp
  assertion/monitor_builder.cpp
  assertion/sequence_converter.cpp
  assertion/sva_syntax.cpp
  context/clock_alias.cpp
  context/clock_tracker.cpp
  context/convert_context.cpp
  context/delay_schedule.cpp
  context/diagnostics.cpp
  context/local_signals.cpp
  context/loop_check.cpp
  context/multi_clock.cpp
  context/net_drivers.cpp
  context/signal_drivers.cpp
  context/symbol_table.cpp
  expr/aggregate_converter.cpp
  expr/cond_alias.cpp
  expr/cond_specializer.cpp
  expr/dynamic_index.cpp
  expr/expr_converter.cpp
  expr/item_matcher.cpp
  expr/operators.cpp
  expr/path_resolver.cpp
  expr/real_arithmetic.cpp
  expr/select_converter.cpp
  expr/system_functions.cpp
  hierarchy/continuous_assigner.cpp
  hierarchy/hierarchy_converter.cpp
  hierarchy/hierarchy_walk.cpp
  hierarchy/loop_counters.cpp
  hierarchy/net_resolver.cpp
  hierarchy/process_converter.cpp
  hierarchy/reset_matcher.cpp
  hierarchy/signal_collector.cpp
  hierarchy/timed_process.cpp
  stmt/branch_merger.cpp
  stmt/loop_unroller.cpp
  stmt/stmt_converter.cpp
  stmt/subroutine_converter.cpp
  stmt/target_writer.cpp
  types/const_eval.cpp
  types/real_literal.cpp
  types/type_converter.cpp)
add_library(formalrnm::frontendlib ALIAS frontendlib)

target_include_directories(
  frontendlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  PRIVATE .
          assertion
          context
          expr
          hierarchy
          stmt
          types)
target_link_libraries(frontendlib PUBLIC formalrnm::irlib formalrnm::transformlib slang::slang)
target_compile_features(frontendlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(frontendlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
