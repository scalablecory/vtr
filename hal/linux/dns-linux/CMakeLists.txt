cmake_minimum_required(VERSION 3.28)
project(vtr-dns-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dns-linux KIND hosted
  DEPS core random allocators coro time async-io pools executor dns uring
  SOURCES src/system_resolver.cpp)
# Each sets up a ring, and names uring for that: none is registered where there is no io_uring.
vtr_test(NAME dns_linux_test SOURCES tests/dns_linux_test.cpp DEPS dns-linux uring)
vtr_test(NAME dns_linux_dropped_test SOURCES tests/dns_linux_dropped_test.cpp
  DEPS dns-linux uring)
vtr_test(NAME dns_linux_search_test SOURCES tests/dns_linux_search_test.cpp DEPS dns-linux uring)
vtr_test(NAME dns_linux_family_test SOURCES tests/dns_linux_family_test.cpp DEPS dns-linux uring)
# In a network namespace of its own, with a small DNS server: no question leaves the machine.
vtr_example(NAME host SOURCES examples/host.cpp DEPS dns-linux random-linux
  OUTPUT examples/host.out DRIVER examples/host.py FOOTPRINT dns-linux)
vtr_example(NAME knock SOURCES examples/knock.cpp DEPS dns-linux random-linux
  OUTPUT examples/knock.out DRIVER examples/knock.py)
# small_network.py skips them where io_uring is refused, as under qemu-user.
foreach(example_test host_runs knock_runs)
  if(TEST ${example_test})
    set_tests_properties(${example_test} PROPERTIES SKIP_RETURN_CODE 77)
  endif()
endforeach()
# Not under qemu-user, which has no io_uring (VTR_URING_RUNS).
if(TARGET host AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  add_test(NAME dns_linux_dnsmasq COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/dnsmasq_test.py $<TARGET_FILE:host>)
  set_tests_properties(dns_linux_dnsmasq PROPERTIES
    LABELS "netns;interop;build-target:host" TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_benchmark(NAME dns_linux_bench SOURCES benchmarks/dns_linux_bench.cpp
  DEPS dns-linux random-linux)
