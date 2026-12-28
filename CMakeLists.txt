# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.20)
project(up_cpor LANGUAGES C CXX)

option(UP_CPOR_TEST_COMPONENTS "Build the C++ tests and add the test oracles to the extension module" OFF)
option(UP_CPOR_SANITIZE "Build with the address and undefined-behaviour sanitizers" OFF)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
if(UP_CPOR_SANITIZE)
  # Some compilers define _FORTIFY_SOURCE. It calls variants of library functions that the sanitizers do not know.
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer
                      -U_FORTIFY_SOURCE)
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
execute_process(COMMAND ${Python_EXECUTABLE} -m pybind11 --cmakedir
                OUTPUT_VARIABLE pybind11_ROOT OUTPUT_STRIP_TRAILING_WHITESPACE)
find_package(pybind11 CONFIG REQUIRED)
file(GLOB binding_sources CONFIGURE_DEPENDS core/bindings/*.cpp)
pybind11_add_module(_core ${binding_sources})
target_link_libraries(_core PRIVATE cpor)
install(TARGETS _core up-cpor-ff LIBRARY DESTINATION up_cpor RUNTIME DESTINATION up_cpor)
if(NOT SKBUILD)
  # A build for development makes the package importable from src/. It copies the files even if they are up to date,
  # because another preset may have put its own there.
  add_custom_target(importable ALL COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:_core> $<TARGET_FILE:up-cpor-ff> ${CMAKE_SOURCE_DIR}/src/up_cpor)
  add_dependencies(importable _core up-cpor-ff)
endif()

if(UP_CPOR_TEST_COMPONENTS)
  file(GLOB oracle_sources CONFIGURE_DEPENDS tests/oracles/*.cpp)
  list(FILTER oracle_sources EXCLUDE REGEX "/bindings\\.cpp$")
  add_library(oracles STATIC ${oracle_sources})
  target_include_directories(oracles PUBLIC tests)
  target_link_libraries(oracles PUBLIC cpor)

  target_compile_definitions(_core PRIVATE UP_CPOR_TEST_COMPONENTS)
  target_sources(_core PRIVATE tests/oracles/bindings.cpp)
  target_link_libraries(_core PRIVATE oracles)

  file(GLOB_RECURSE test_sources CONFIGURE_DEPENDS tests/core/*.cpp)
  add_executable(core_tests ${test_sources})
  target_include_directories(core_tests SYSTEM PRIVATE third_party)
  target_link_libraries(core_tests PRIVATE oracles)
  if(NOT APPLE)
    # See tests/core/allocations.cpp and tests/core/classical/ff_process_planner_test.cpp.
    target_link_options(core_tests PRIVATE -Wl,--wrap=realloc,--wrap=send,--wrap=recv,--wrap=waitpid,--wrap=kill)
  endif()
  target_compile_definitions(core_tests PRIVATE UP_CPOR_FF_HELPER="$<TARGET_FILE:up-cpor-ff>")
  add_dependencies(core_tests up-cpor-ff)
  enable_testing()
  add_test(NAME core_tests COMMAND core_tests)
  add_test(NAME python_tests COMMAND ${Python_EXECUTABLE} -m pytest -n auto WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  if(UP_CPOR_SANITIZE)
    # Tests throw tens of thousands of exceptions. Each is slow while uses of a stack frame after its end are looked for.
    set(asan_options detect_stack_use_after_return=0)
    set_tests_properties(core_tests PROPERTIES ENVIRONMENT ASAN_OPTIONS=${asan_options})
    # The interpreter is built without the sanitizers. The library that intercepts its calls and those of libstdc++ has
    # to come first, and what it leaks is not ours. The benchmark harness has no native code and limits its memory, and
    # the end-to-end tests take too long.
    foreach(library asan stdc++)
      execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-file-name=lib${library}.so
                      OUTPUT_VARIABLE path OUTPUT_STRIP_TRAILING_WHITESPACE)
      list(APPEND preload ${path})
    endforeach()
    list(JOIN preload ":" preload)
    set(environment LD_PRELOAD=${preload} ASAN_OPTIONS=${asan_options}:detect_leaks=0
                    "PYTEST_ADDOPTS=tests/python --ignore=tests/python/benchmarks")
    set_tests_properties(python_tests PROPERTIES ENVIRONMENT "${environment}")
  endif()
endif()
