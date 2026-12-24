# configlib: Verification jobs, the registry of their options, and the TOML job loader.
add_library(configlib STATIC job_config.cpp option_registry.cpp toml_reader.cpp)
add_library(formalrnm::configlib ALIAS configlib)

target_include_directories(
  configlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(
  configlib
  PUBLIC formalrnm::frontendlib formalrnm::proverlib
  PRIVATE formalrnm::supportlib tomlplusplus::tomlplusplus)
target_compile_features(configlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(configlib)
