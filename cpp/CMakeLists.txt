cmake_minimum_required(VERSION 3.15)
project(CPOR_Native_Core C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# FF planner (Hoffmann's FF-v2.3). The problem is loaded directly into FF's
# connectivity graph by ff_api.c; FF's own PDDL front end is compiled but unused.
set(FF_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../FF-v2.3")
include_directories(${FF_DIR})
set(FF_SOURCES
    ${FF_DIR}/ff_api.c ${FF_DIR}/search.c ${FF_DIR}/relax.c
    ${FF_DIR}/parse.c ${FF_DIR}/inst_easy.c ${FF_DIR}/inst_hard.c
    ${FF_DIR}/inst_final.c ${FF_DIR}/inst_pre.c ${FF_DIR}/orderings.c
    ${FF_DIR}/output.c ${FF_DIR}/memory.c
)
add_library(ff_engine STATIC ${FF_SOURCES})
set_property(TARGET ff_engine PROPERTY POSITION_INDEPENDENT_CODE ON)
set_source_files_properties(${FF_SOURCES} PROPERTIES COMPILE_FLAGS "-w -fcommon")

# The engine, loaded by Python (up_cpor/native_api.py).
add_library(cpor_core SHARED
    native_bridge.cpp CPORSolver.cpp SDRPlanner.cpp BeliefState.cpp
    FFBridge.cpp FFSolver.cpp SDRSampler.cpp ff_globals.c
)
target_link_libraries(cpor_core PUBLIC ff_engine z3)
target_compile_options(cpor_core PRIVATE -O3 -march=native -ffast-math)

# Test programs: each exits with a non-zero status on failure. Run them all with `ctest`.
enable_testing()
set(CPOR_TESTS
    test_state test_evaluator test_constraints test_regression test_history_encoding
    test_translation test_sdr test_solver test_integration
)
foreach(test_name ${CPOR_TESTS})
    add_executable(${test_name} tests/${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE cpor_core z3)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()
