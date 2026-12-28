cmake_minimum_required(VERSION 3.28)
project(vtr-simulation VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Hosted-only: uses the standard library heap and containers (see README). netstack and
# executor for vtr/net/testing/sim_network.hpp, the simulated network of native stacks.
vtr_library(NAME simulation KIND portable DEPS async-io allocators pools random netstack executor
  SOURCES src/world.cpp src/devices.cpp src/exchange_stream.cpp src/trial.cpp src/test_bench.cpp
    src/search.cpp)
vtr_test(NAME simulation_contracts_test SOURCES tests/contracts_test.cpp DEPS simulation pools)
vtr_test(NAME simulation_exchange_test SOURCES tests/simulation_exchange_test.cpp DEPS simulation pools)
vtr_test(NAME simulation_pipe_test SOURCES tests/simulation_pipe_test.cpp DEPS simulation pools)
vtr_test(NAME simulation_lifetime_test SOURCES tests/lifetime_test.cpp DEPS simulation pools)
vtr_test(NAME simulation_stop_sweep_test SOURCES tests/simulation_stop_sweep_test.cpp DEPS simulation executor netstack)
vtr_test(NAME simulation_stall_test SOURCES tests/simulation_stall_test.cpp
  DEPS simulation executor netstack pools allocators)
if(TARGET simulation_stall_test)
  # It brings a page source of its own (vtr/allocators/testing/refused_frames.hpp).
  set_target_properties(simulation_stall_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(simulation_stall_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
vtr_test(NAME simulation_search_test SOURCES tests/simulation_search_test.cpp
  DEPS simulation executor pools)
vtr_test(NAME simulation_asked_test SOURCES tests/simulation_asked_test.cpp
  DEPS simulation executor pools)
if(TARGET simulation_search_test AND VTR_COMPILE_TESTS)
  # What would never run, or whose answer nobody would read: tests/simulation_refused.cpp.
  set(refused_flags ${CMAKE_CURRENT_BINARY_DIR}/simulation_refused.rsp)
  file(GENERATE OUTPUT ${refused_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:simulation_search_test,INCLUDE_DIRECTORIES>,\n-I>\n")
  set(refused_expect "" "the test of a search returns void" "the test of a search returns void"
    "a coroutine here would never run" "a coroutine here would never run"
    "the test of a search returns void" "nodiscard")
  foreach(n RANGE 6)
    add_test(NAME simulation_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -Werror -DVTR_CASE=${n} @${refused_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/simulation_refused.cpp)
    set_tests_properties(simulation_refused_${n} PROPERTIES TIMEOUT 60
      LABELS "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/simulation_refused.cpp")
    if(NOT n EQUAL 0)
      list(GET refused_expect ${n} expect)
      set_tests_properties(simulation_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
endif()
vtr_test(NAME simulation_story_test SOURCES tests/simulation_story_test.cpp
  DEPS simulation executor netstack pools)
vtr_benchmark(NAME simulation_bench SOURCES benchmarks/simulation_bench.cpp DEPS simulation pools)
vtr_example(NAME simulation_pizza
  SOURCES examples/simulation_pizza.cpp examples/evening.hpp examples/pizza.hpp
  DEPS simulation executor pools OUTPUT examples/simulation_pizza.out STATUS 1
  FOOTPRINT simulation)
vtr_example(NAME simulation_careful
  SOURCES examples/simulation_careful.cpp examples/evening.hpp examples/pizza.hpp
  DEPS simulation executor pools OUTPUT examples/simulation_careful.out)
vtr_example(NAME simulation_memory SOURCES examples/simulation_memory.cpp examples/pizza.hpp
  DEPS simulation executor pools OUTPUT examples/simulation_memory.out)
vtr_example(NAME simulation_pieces SOURCES examples/simulation_pieces.cpp
  DEPS simulation executor pools OUTPUT examples/simulation_pieces.out)
