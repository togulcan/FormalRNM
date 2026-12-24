add_subdirectory(supportlib)
add_subdirectory(irlib)
add_subdirectory(transformlib)
add_subdirectory(reportlib)
add_subdirectory(exportlib)
add_subdirectory(frontendlib)
add_subdirectory(proverlib)
add_subdirectory(replaylib)
add_subdirectory(configlib)
add_subdirectory(sessionlib)
add_subdirectory(tcllib)
add_subdirectory(clilib)

if(FORMALRNM_BUILD_PYTHON)
  add_subdirectory(pybindlib)
endif()

# ---------------------------------------------------------------------------
# CLI executable
# ---------------------------------------------------------------------------
add_executable(formalrnm main.cpp)
target_link_libraries(formalrnm PRIVATE formalrnm::clilib)
formalrnm_apply_warnings(formalrnm)

install(TARGETS formalrnm RUNTIME DESTINATION bin)
