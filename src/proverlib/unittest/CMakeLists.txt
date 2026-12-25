add_executable(
  proverlib_tests
  bmc_bitvector_test.cpp
  bmc_real_test.cpp
  bmc_test.cpp
  coi_test.cpp
  kinduction_test.cpp
  property_selection_test.cpp
  simplify_equivalence_test.cpp
  spacer_test.cpp
  vacuity_cover_test.cpp
  z3_encoder_test.cpp)
target_include_directories(proverlib_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../encoding)
target_link_libraries(proverlib_tests PRIVATE formalrnm::proverlib formalrnm::exportlib
                                              Catch2::Catch2WithMain)
formalrnm_apply_warnings(proverlib_tests)

add_test(NAME "unit: coi" COMMAND proverlib_tests "[coi]")
add_test(NAME "unit: bmc" COMMAND proverlib_tests "[bmc]")
add_test(NAME "unit: encoder" COMMAND proverlib_tests "[encoder]")
add_test(NAME "unit: kinduction" COMMAND proverlib_tests "[kinduction]")
add_test(NAME "unit: cover" COMMAND proverlib_tests "[cover]")
add_test(NAME "unit: vacuity" COMMAND proverlib_tests "[vacuity]")
add_test(NAME "unit: spacer" COMMAND proverlib_tests "[spacer]")
