cmake_minimum_required(VERSION 3.16)

project(jotson VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(Threads REQUIRED)

option(JOTSON_BUILD_CLI "Build the jsonfmt command-line tool" ON)
option(JOTSON_BUILD_TESTS "Build the unit tests" ON)
option(JOTSON_BUILD_EXAMPLES "Build the examples" ON)

# 库本体：不包含 src/main.cpp。
add_library(jotson
  src/value.cpp
  src/parser.cpp
  src/printer.cpp
  src/query.cpp
  src/query_on_demand.cpp
  src/query_on_demand_fast.cpp
  src/structural_index.cpp
)
add_library(jotson::jotson ALIAS jotson)

target_compile_features(jotson PUBLIC cxx_std_17)
target_link_libraries(jotson PUBLIC Threads::Threads)
target_include_directories(jotson PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(jotson PRIVATE -Wall -Wextra)
endif()

if(JOTSON_BUILD_CLI)
  add_executable(jsonfmt src/main.cpp)
  target_link_libraries(jsonfmt PRIVATE jotson::jotson)
endif()

if(JOTSON_BUILD_TESTS)
  enable_testing()
  add_executable(test_json tests/test_json.cpp)
  target_link_libraries(test_json PRIVATE jotson::jotson)
  add_test(NAME jotson_tests COMMAND test_json)

  add_executable(test_query_on_demand tests/test_query_on_demand.cpp)
  target_link_libraries(test_query_on_demand PRIVATE jotson::jotson)
  add_test(NAME jotson_on_demand_tests COMMAND test_query_on_demand)

  add_executable(test_sax tests/test_sax.cpp)
  target_link_libraries(test_sax PRIVATE jotson::jotson)
  add_test(NAME jotson_sax_tests COMMAND test_sax)

  add_executable(test_ndjson tests/test_ndjson.cpp)
  target_link_libraries(test_ndjson PRIVATE jotson::jotson)
  add_test(NAME jotson_ndjson_tests COMMAND test_ndjson)

  add_executable(test_ndjson_parallel tests/test_ndjson_parallel.cpp)
  target_link_libraries(test_ndjson_parallel PRIVATE jotson::jotson)
  add_test(NAME jotson_ndjson_parallel_tests COMMAND test_ndjson_parallel)

  add_executable(test_structural_index tests/test_structural_index.cpp)
  target_link_libraries(test_structural_index PRIVATE jotson::jotson)
  add_test(NAME jotson_structural_index_tests COMMAND test_structural_index)
endif()

if(JOTSON_BUILD_EXAMPLES)
  add_executable(jotson_example examples/parse_config.cpp)
  target_link_libraries(jotson_example PRIVATE jotson::jotson)
endif()

install(TARGETS jotson
  EXPORT jotsonTargets
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(EXPORT jotsonTargets
  FILE jotsonTargets.cmake
  NAMESPACE jotson::
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/jotson
)

configure_package_config_file(
  cmake/jotsonConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/jotsonConfig.cmake
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/jotson
)

write_basic_package_version_file(
  ${CMAKE_CURRENT_BINARY_DIR}/jotsonConfigVersion.cmake
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion
)

install(FILES
  ${CMAKE_CURRENT_BINARY_DIR}/jotsonConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/jotsonConfigVersion.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/jotson
)
