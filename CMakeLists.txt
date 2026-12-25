# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.20)
project(up_cpor LANGUAGES C CXX)

option(UP_CPOR_TEST_COMPONENTS "Build the C++ tests and add the test oracles to the extension module" OFF)
option(UP_CPOR_SANITIZE "Build with the address and undefined-behaviour sanitizers" OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
if(UP_CPOR_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

file(GLOB ff_sources CONFIGURE_DEPENDS third_party/ff/*.c)
add_library(ff STATIC ${ff_sources})
target_include_directories(ff PUBLIC third_party/ff)
target_compile_options(ff PRIVATE -Wall -Wextra -Wpedantic)

add_executable(up-cpor-ff ff_helper/main.c)
target_link_libraries(up-cpor-ff PRIVATE ff)
target_compile_options(up-cpor-ff PRIVATE -Wall -Wextra -Wpedantic)

add_library(minisat STATIC third_party/minisat/minisat/core/Solver.cc)
target_include_directories(minisat SYSTEM PUBLIC third_party/minisat)
target_compile_options(minisat PRIVATE -ffp-contract=off)

file(GLOB_RECURSE core_sources CONFIGURE_DEPENDS core/*.cpp)
list(FILTER core_sources EXCLUDE REGEX "/core/bindings/")
add_library(cpor STATIC ${core_sources})
target_include_directories(cpor PUBLIC core PRIVATE ff_helper)
target_compile_options(cpor PUBLIC -Wall -Wextra -Wpedantic)
target_link_libraries(cpor PRIVATE minisat)

find_package(Python COMPONENTS Interpreter Development.Module REQUIRED)
find_package(pybind11 CONFIG REQUIRED)
file(GLOB binding_sources CONFIGURE_DEPENDS core/bindings/*.cpp)
pybind11_add_module(_core ${binding_sources})
target_link_libraries(_core PRIVATE cpor)
install(TARGETS _core up-cpor-ff LIBRARY DESTINATION up_cpor RUNTIME DESTINATION up_cpor)
if(NOT SKBUILD)  # a build for development makes the package importable from src/
  set_target_properties(_core up-cpor-ff PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/src/up_cpor
                                                    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/src/up_cpor)
endif()

if(UP_CPOR_TEST_COMPONENTS)
  file(GLOB_RECURSE oracle_sources CONFIGURE_DEPENDS tests/oracles/*.cpp)
  file(GLOB_RECURSE test_sources CONFIGURE_DEPENDS tests/core/*.cpp)

  target_compile_definitions(_core PRIVATE UP_CPOR_TEST_COMPONENTS)
  target_include_directories(_core PRIVATE tests)
  target_sources(_core PRIVATE ${oracle_sources})

  list(FILTER oracle_sources EXCLUDE REGEX "/bindings\\.cpp$")
  add_executable(core_tests ${test_sources} ${oracle_sources})
  target_include_directories(core_tests PRIVATE tests)
  target_include_directories(core_tests SYSTEM PRIVATE third_party)
  target_link_libraries(core_tests PRIVATE cpor)
  target_compile_definitions(core_tests PRIVATE UP_CPOR_FF_HELPER="$<TARGET_FILE:up-cpor-ff>")
  add_dependencies(core_tests up-cpor-ff)
  enable_testing()
  add_test(NAME core_tests COMMAND core_tests)
endif()
