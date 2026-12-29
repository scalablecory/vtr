# The load tool of the benchmark suite (decision 0285): it makes requests of a web server and says
# how many a second it answers and how long they take.
cmake_minimum_required(VERSION 3.28)
project(vtr-load VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

set(load_deps network http arena executor sync async-io buffer coro time)
vtr_test(NAME load_histogram_test SOURCES tests/load_histogram_test.cpp
  DEPS http arena time random)
vtr_test(NAME load_worker_test SOURCES tests/load_worker_test.cpp
  DEPS ${load_deps} network-testing TIMEOUT 60)
