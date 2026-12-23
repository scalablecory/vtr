cmake_minimum_required(VERSION 3.28)
project(vtr-allocators-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME allocators-windows KIND hosted DEPS allocators SOURCES src/virtual_provider.cpp)
target_link_libraries(vtr_allocators_windows PUBLIC onecore) # VirtualAlloc2
# The system page source (decision 0113 item 5): cmake/vtr.cmake (_vtr_link_common) links
# these objects into every Windows executable.
if(NOT TARGET vtr_allocators_windows_pages)
  add_library(vtr_allocators_windows_pages OBJECT src/system_chunks.cpp)
  target_link_libraries(vtr_allocators_windows_pages
    PRIVATE vtr_allocators vtr_warnings vtr_profile INTERFACE onecore)
endif()
vtr_test(NAME allocators_windows_pages_test SOURCES tests/allocators_windows_pages_test.cpp
  DEPS allocators-windows)
vtr_test(NAME allocators_windows_test SOURCES tests/virtual_provider_test.cpp
  DEPS allocators-windows)
vtr_example(NAME virtual_example SOURCES examples/virtual_example.cpp DEPS allocators-windows
  RUN FOOTPRINT allocators-windows)
vtr_benchmark(NAME virtual_bench SOURCES benchmarks/virtual_bench.cpp DEPS allocators-windows)
