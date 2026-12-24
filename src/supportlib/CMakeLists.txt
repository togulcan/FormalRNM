# supportlib: Small building blocks without any knowledge of formal verification.
find_package(Threads REQUIRED)

add_library(supportlib STATIC parallel.cpp parse_number.cpp)
add_library(formalrnm::supportlib ALIAS supportlib)

target_include_directories(
  supportlib PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(supportlib PUBLIC Threads::Threads)
target_compile_features(supportlib PUBLIC cxx_std_20)
formalrnm_apply_warnings(supportlib)

if(FORMALRNM_BUILD_TESTS)
  add_subdirectory(unittest)
endif()
