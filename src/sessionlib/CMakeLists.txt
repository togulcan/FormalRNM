# sessionlib: Stateful verification Session orchestration & TOML job loader.
add_library(sessionlib STATIC job_config.cpp session.cpp session_options.cpp)
add_library(formalrnm::sessionlib ALIAS sessionlib)

target_include_directories(
  sessionlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(
  sessionlib
  PUBLIC formalrnm::frontendlib formalrnm::proverlib
  PRIVATE tomlplusplus::tomlplusplus)
target_compile_features(sessionlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(sessionlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
