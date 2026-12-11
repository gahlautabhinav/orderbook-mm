cmake_minimum_required(VERSION 3.25)
project(orderbook_mm LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(LOB_NATIVE "Build with -march=native (benchmark builds only)" OFF)
set(LOB_SANITIZE "" CACHE STRING "Sanitizers: empty, address,undefined, or thread")

add_compile_options(-Wall -Wextra -Wpedantic)
if(LOB_NATIVE)
  add_compile_options(-march=native)
endif()
if(LOB_SANITIZE)
  add_compile_options(-fsanitize=${LOB_SANITIZE} -fno-omit-frame-pointer)
  add_link_options(-fsanitize=${LOB_SANITIZE})
endif()

add_library(lob INTERFACE)
target_include_directories(lob INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(lob INTERFACE cxx_std_20)

enable_testing()
find_package(GTest REQUIRED)
add_subdirectory(tests)

add_executable(lobgen tools/lobgen.cpp)
target_link_libraries(lobgen PRIVATE lob)
add_executable(lob_mmsim tools/mmsim.cpp)
target_link_libraries(lob_mmsim PRIVATE lob)

find_package(Threads REQUIRED)
add_executable(lob_latency bench/latency.cpp)
target_link_libraries(lob_latency PRIVATE lob)
add_executable(lob_pipeline bench/pipeline.cpp)
target_link_libraries(lob_pipeline PRIVATE lob Threads::Threads)

# Micro-benchmarks only: the library and tests build without Google Benchmark.
find_package(benchmark QUIET)
if(benchmark_FOUND)
  add_executable(lob_micro bench/micro.cpp)
  target_link_libraries(lob_micro PRIVATE lob benchmark::benchmark_main)
else()
  message(STATUS "Google Benchmark not found: lob_micro not built")
endif()

# Python bindings for the notebook. Needs the Python headers (python3-dev) and pybind11;
# skipped with a message when either is missing, so the C++ build never depends on them.
option(LOB_BUILD_PYTHON "Build the lobpy pybind11 module" ON)
if(LOB_BUILD_PYTHON AND NOT LOB_SANITIZE)  # a sanitizer-built module cannot load into a normal Python
  find_package(Python 3 COMPONENTS Interpreter Development.Module)
  if(Python_FOUND)
    set(PYBIND11_FINDPYTHON ON)
    find_package(pybind11 CONFIG)
  endif()
  if(Python_FOUND AND pybind11_FOUND)
    pybind11_add_module(lobpy python/bindings.cpp)
    target_link_libraries(lobpy PRIVATE lob)
    # Test interpreter needs numpy + pytest: the project venv if present, else the found Python.
    # Re-evaluated on every configure (not cached), so creating the venv later is picked up.
    # Override with -DLOB_TEST_PYTHON=<path>.
    if(NOT DEFINED LOB_TEST_PYTHON)
      if(EXISTS "$ENV{HOME}/venvs/orderbook-mm/bin/python")
        set(LOB_TEST_PYTHON "$ENV{HOME}/venvs/orderbook-mm/bin/python")
      else()
        set(LOB_TEST_PYTHON "${Python_EXECUTABLE}")
      endif()
    endif()
    add_test(NAME lobpy.pytest
             COMMAND ${LOB_TEST_PYTHON} -m pytest -q -p no:cacheprovider ${CMAKE_SOURCE_DIR}/python/test_lobpy.py)
    set_tests_properties(lobpy.pytest PROPERTIES ENVIRONMENT "PYTHONPATH=$<TARGET_FILE_DIR:lobpy>")
  else()
    message(STATUS "lobpy not built: needs python3-dev and pybind11 (LOB_BUILD_PYTHON=OFF to silence)")
  endif()
endif()
