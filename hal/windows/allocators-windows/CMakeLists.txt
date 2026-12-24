cmake_minimum_required(VERSION 3.28)
project(vtr-allocators-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME allocators-windows KIND hosted DEPS allocators SOURCES src/virtual_provider.cpp)
target_link_libraries(vtr_allocators_windows PUBLIC onecore) # VirtualAlloc2
# vtr::system-pages (decision 0113 item 5), which allocators links in a Windows build.
vtr_system_pages(SOURCES src/system_chunks.cpp LIBS onecore)
vtr_test(NAME allocators_windows_pages_test SOURCES tests/allocators_windows_pages_test.cpp
  DEPS allocators-windows)
vtr_test(NAME allocators_windows_test SOURCES tests/allocators_windows_test.cpp
  DEPS allocators-windows)
vtr_example(NAME virtual_example SOURCES examples/virtual_example.cpp DEPS allocators-windows
  OUTPUT examples/virtual_example.out FOOTPRINT allocators-windows)
vtr_benchmark(NAME virtual_bench SOURCES benchmarks/virtual_bench.cpp DEPS allocators-windows)
