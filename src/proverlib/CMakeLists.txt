# proverlib: Z3-backed Bounded Model Checker (QF_BV + QF_LRA) and VCD writer.
# Depends only on irlib + Z3 (no slang dependency).
add_library(proverlib STATIC bmc.cpp vcd.cpp)
add_library(formalrnm::proverlib ALIAS proverlib)

target_include_directories(
  proverlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(proverlib PUBLIC formalrnm::irlib formalrnm::z3)
target_compile_features(proverlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(proverlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
