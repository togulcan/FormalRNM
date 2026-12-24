# sessionlib: Stateful verification Session.
add_library(sessionlib STATIC session.cpp)
add_library(formalrnm::sessionlib ALIAS sessionlib)

target_include_directories(
  sessionlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(
  sessionlib PUBLIC formalrnm::configlib formalrnm::frontendlib formalrnm::proverlib
                    formalrnm::exportlib formalrnm::reportlib
             PRIVATE formalrnm::replaylib)
target_compile_features(sessionlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(sessionlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
