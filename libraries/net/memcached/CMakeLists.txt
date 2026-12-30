cmake_minimum_required(VERSION 3.28)
project(vtr-memcached VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME memcached KIND portable
  DEPS core charconv time allocators coro executor sync async-io network
  SOURCES src/keeper.cpp src/line.cpp src/wire.cpp)
vtr_test(NAME memcached_wire_test SOURCES tests/memcached_wire_test.cpp DEPS memcached random)
foreach(t memcached_cache_test memcached_cores_test memcached_orders_test memcached_random_test
          memcached_trouble_test)
  vtr_test(NAME ${t} SOURCES tests/${t}.cpp DEPS memcached network-testing simulation)
endforeach()
vtr_test(NAME memcached_line_test SOURCES tests/memcached_line_test.cpp DEPS memcached)
vtr_test(NAME memcached_memory_test SOURCES tests/memcached_memory_test.cpp
  DEPS memcached network-testing REFUSES_NTH)
vtr_benchmark(NAME memcached_bench SOURCES benchmarks/memcached_bench.cpp DEPS memcached net-system)
vtr_example(NAME primes SOURCES examples/primes.cpp examples/typed.py DEPS memcached net-system
  OUTPUT examples/primes.out DRIVER examples/primes.py FOOTPRINT memcached)
vtr_example(NAME sessions SOURCES examples/sessions.cpp examples/sessions.hpp examples/typed.py
  DEPS memcached net-system random charconv
  OUTPUT examples/sessions.out DRIVER examples/sessions.py)
vtr_example(NAME prices SOURCES examples/prices.cpp DEPS memcached network-testing
  OUTPUT examples/prices.out)
vtr_example(NAME accounts SOURCES examples/accounts.cpp DEPS memcached network-testing
  OUTPUT examples/accounts.out)
vtr_example(NAME sessions_test SOURCES examples/sessions_test.cpp
  DEPS memcached network-testing random charconv OUTPUT examples/sessions_test.out)
foreach(t primes_runs sessions_runs) # each starts a server of its own (tests/own_server.py)
  if(TEST ${t})
    set_tests_properties(${t} PROPERTIES SKIP_RETURN_CODE 77)
  endif()
endforeach()
# Against a real server, which it stops, lets go on, kills and starts again. The limit of time is
# for one that hangs.
if(VTR_BUILD_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
  vtr_require(net-linux)
  add_executable(memcached_peer tests/memcached_peer.cpp)
  target_link_libraries(memcached_peer PRIVATE vtr::memcached vtr::net-linux)
  _vtr_link_common(memcached_peer)
  add_test(NAME memcached_peer_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/memcached_peer_test.py $<TARGET_FILE:memcached_peer>)
  set_tests_properties(memcached_peer_test PROPERTIES
    LABELS "build-target:memcached_peer" TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()
vtr_fuzz(NAME memcached_fuzz SOURCES fuzz/memcached_fuzz.cpp DEPS memcached
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
