# clilib: CLI argument parser and command dispatcher.
add_library(clilib STATIC cli_command.cpp cli_options.cpp cli_parser.cpp cli_runner.cpp
                          cli_usage.cpp)
add_library(formalrnm::clilib ALIAS clilib)

target_include_directories(
  clilib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(clilib PUBLIC formalrnm::configlib formalrnm::sessionlib
                                    formalrnm::tcllib)
target_compile_definitions(clilib PRIVATE FORMALRNM_VERSION="${PROJECT_VERSION}")
target_compile_features(clilib PUBLIC cxx_std_20)
formalrnm_apply_warnings(clilib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
