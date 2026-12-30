cmake_minimum_required(VERSION 3.28)
project(vtr-network VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME network KIND portable HEADER_ONLY
  DEPS core allocators random coro time async-io buffer executor dns sync members)
vtr_test(NAME network_dealing_test SOURCES tests/network_dealing_test.cpp DEPS network)
vtr_test(NAME network_doors_test SOURCES tests/network_doors_test.cpp DEPS network)
vtr_test(NAME network_free_port_test SOURCES tests/network_free_port_test.cpp DEPS network)
# It replaces operator new, as ThreadSanitizer's runtime does, with memory from aligned_alloc, which
# Windows does not have.
if(NOT WIN32 AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
  vtr_test(NAME network_doors_memory_test SOURCES tests/network_doors_memory_test.cpp DEPS network)
endif()
vtr_test(NAME network_dealing_model_test SOURCES tests/network_dealing_model_test.cpp DEPS network
  TIMEOUT 60 SHARDS 4)
if(TARGET network_dealing_model_test)
  target_compile_options(network_dealing_model_test PRIVATE -O2) # as sync_rings_test
  if(CMAKE_CXX_FLAGS MATCHES "-fsanitize")
    target_compile_definitions(network_dealing_model_test PRIVATE VTR_THINGS=1)
  endif()
endif()
vtr_test(NAME network_passing_test SOURCES tests/network_passing_test.cpp DEPS network)
vtr_test(NAME network_passing_model_test SOURCES tests/network_passing_model_test.cpp DEPS network
  TIMEOUT 60)
if(TARGET network_passing_model_test)
  target_compile_options(network_passing_model_test PRIVATE -O2)
  if(CMAKE_CXX_FLAGS MATCHES "-fsanitize")
    target_compile_definitions(network_passing_model_test PRIVATE VTR_PREEMPTIONS=1)
  endif()
endif()
# On the network of the system that is built for. http, mdns and ntp: that needs_network knows
# their classes (sync: a list for http's).
vtr_test(NAME network_test SOURCES tests/network_test.cpp
  DEPS network net-system http mdns ntp sync)
# A program that returns a part of a network that net::run made must not compile
# (tests/network_run_refused.cpp): case 0 compiles, the others fail with the static_assert's message.
# The flags are network_test's, in a response file.
if(TARGET network_test AND VTR_COMPILE_TESTS)
  set(run_refused_flags ${CMAKE_CURRENT_BINARY_DIR}/run_refused_flags.rsp)
  set(run_includes "$<TARGET_PROPERTY:network_test,INCLUDE_DIRECTORIES>")
  set(run_definitions "$<TARGET_PROPERTY:network_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${run_refused_flags} CONTENT
    "-I$<JOIN:${run_includes},\n-I>\n$<$<BOOL:${run_definitions}>:-D$<JOIN:${run_definitions},\n-D>>\n")
  foreach(n RANGE 2)
    add_test(NAME network_run_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${run_refused_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/network_run_refused.cpp)
    set_tests_properties(network_run_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/network_run_refused.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(network_run_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "the network is gone when this returns")
    endif()
  endforeach()
  # Never built: clang-tidy has the file's flags from here, and not from another test's.
  add_library(network_run_refused_flags OBJECT EXCLUDE_FROM_ALL tests/network_run_refused.cpp)
  target_compile_features(network_run_refused_flags PRIVATE cxx_std_23)
  target_include_directories(network_run_refused_flags PRIVATE ${run_includes})
  target_compile_definitions(network_run_refused_flags PRIVATE ${run_definitions} VTR_CASE=0)
endif()
# ASKS_NAMES: its resolver opens the socket for a question, though no server is asked.
vtr_benchmark(NAME network_bench SOURCES benchmarks/network_bench.cpp DEPS network net-system
  ASKS_NAMES)
# Its driver's server is on Linux: on Windows the program is built and not run.
set(network_first_output OUTPUT examples/network_first.out DRIVER examples/network_first.py)
if(WIN32)
  set(network_first_output "")
endif()
vtr_example(NAME network_first SOURCES examples/network_first.cpp DEPS network net-system
  ASKS_NAMES ${network_first_output} FOOTPRINT network)
