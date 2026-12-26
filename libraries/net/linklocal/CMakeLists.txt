cmake_minimum_required(VERSION 3.28)
project(vtr-linklocal VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME linklocal KIND portable HEADER_ONLY DEPS core random coro time async-io)
vtr_test(NAME linklocal_test SOURCES tests/linklocal_test.cpp DEPS linklocal executor simulation
         TIMEOUT 60)
vtr_test(NAME linklocal_stack_test SOURCES tests/linklocal_stack.cpp tests/linklocal_sweep_test.cpp
         DEPS linklocal netstack executor simulation TIMEOUT 60)
vtr_example(NAME linklocal_example SOURCES examples/linklocal_example.cpp DEPS linklocal
            OUTPUT examples/linklocal_example.out FOOTPRINT linklocal)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # a TAP device
  vtr_example(NAME linklocal_first SOURCES examples/linklocal_first.cpp examples/tap_machine.hpp
              DEPS linklocal netstack executor uring random-linux
              OUTPUT examples/linklocal_first.out DRIVER examples/linklocal_first.py)
  if(TEST linklocal_first_runs) # tools/netns/example_net.py skips it where Linux gives no such
    set_tests_properties(linklocal_first_runs PROPERTIES SKIP_RETURN_CODE 77) # network
  endif()
endif()
foreach(example linklocal_workshop linklocal_neighbors linklocal_cost)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp examples/workshop.hpp
              DEPS linklocal dhcp netstack executor simulation OUTPUT examples/${example}.out)
endforeach()
vtr_benchmark(NAME linklocal_bench SOURCES benchmarks/linklocal_bench.cpp DEPS linklocal)
