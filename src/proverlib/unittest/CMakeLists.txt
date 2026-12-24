add_executable(proverlib_tests coi_test.cpp bmc_test.cpp kinduction_test.cpp
                               vacuity_cover_test.cpp vcd_test.cpp
                               smt_exporter_test.cpp spacer_test.cpp
                               property_selection_test.cpp)
target_include_directories(proverlib_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(proverlib_tests PRIVATE formalrnm::proverlib
                                              Catch2::Catch2WithMain)
formalrnm_apply_warnings(proverlib_tests)

add_test(NAME "unit: coi" COMMAND proverlib_tests "[coi]")
add_test(NAME "unit: bmc" COMMAND proverlib_tests "[bmc]")
add_test(NAME "unit: kinduction" COMMAND proverlib_tests "[kinduction]")
add_test(NAME "unit: cover" COMMAND proverlib_tests "[cover]")
add_test(NAME "unit: vacuity" COMMAND proverlib_tests "[vacuity]")
add_test(NAME "unit: vcd" COMMAND proverlib_tests "[vcd]")
add_test(NAME "unit: smt_export" COMMAND proverlib_tests "[smt]")
add_test(NAME "unit: spacer" COMMAND proverlib_tests "[spacer]")
