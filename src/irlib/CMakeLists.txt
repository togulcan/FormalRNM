# irlib: Zero-dependency mixed-domain TransitionSystem IR (BitVec + Real).
add_library(irlib STATIC transition_system.cpp ir_printer.cpp ir_simplify.cpp ir_validator.cpp)
add_library(formalrnm::irlib ALIAS irlib)

target_include_directories(
  irlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(irlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(irlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
