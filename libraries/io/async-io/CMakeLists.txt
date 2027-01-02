cmake_minimum_required(VERSION 3.28)
project(vtr-async-io VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME async-io KIND portable HEADER_ONLY DEPS core buffer coro time)
vtr_test(NAME async_io_test SOURCES tests/async_io_test.cpp tests/async_io_legacy_test.cpp tests/async_io_packet_test.cpp tests/async_io_stream_test.cpp tests/async_io_adapters_test.cpp tests/async_io_growing_table_test.cpp tests/async_io_accept_gate_test.cpp tests/async_io_within_test.cpp tests/async_io_link_change_test.cpp tests/async_io_must_test.cpp tests/async_io_write_mode_test.cpp DEPS async-io pools)
vtr_test(NAME async_io_received_pieces_test SOURCES tests/async_io_received_pieces_test.cpp DEPS async-io)
# What io::within cannot give a limit does not compile (tests/async_io_within_refused.cpp):
# case 0 must compile, each other fails with its static_assert's message. The include
# directories and definitions are async_io_test's, in a response file.
if(TARGET async_io_test AND VTR_COMPILE_TESTS)
  set(within_refused_flags ${CMAKE_CURRENT_BINARY_DIR}/within_refused_flags.rsp)
  set(within_includes "$<TARGET_PROPERTY:async_io_test,INCLUDE_DIRECTORIES>")
  set(within_definitions "$<TARGET_PROPERTY:async_io_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${within_refused_flags} CONTENT
    "-I$<JOIN:${within_includes},\n-I>\n$<$<BOOL:${within_definitions}>:-D$<JOIN:${within_definitions},\n-D>>\n")
  set(within_refused_expect "compiles" "needs `canceled` and `timed_out`"
    "cannot say that the time was up" "cannot say that the time was up")
  foreach(n 0 1 2 3)
    add_test(NAME async_io_within_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${within_refused_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/async_io_within_refused.cpp)
    set_tests_properties(async_io_within_refused_${n} PROPERTIES TIMEOUT 60
      LABELS "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/async_io_within_refused.cpp")
    if(NOT n EQUAL 0)
      list(GET within_refused_expect ${n} expect)
      set_tests_properties(async_io_within_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
endif()
vtr_test(NAME async_io_receive_window_test SOURCES tests/async_io_receive_window_test.cpp
  DEPS async-io random)
# Uploads in virtual time beside fixed windows; it prints the tables of tests/README.md.
vtr_test(NAME async_io_receive_window_trial SOURCES tests/async_io_receive_window_trial.cpp
  DEPS async-io)
# It replaces operator new, which ThreadSanitizer's runtime defines too: it does not link there.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
  vtr_test(NAME async_io_adapter_allocation_test SOURCES tests/async_io_adapter_allocation_test.cpp DEPS async-io pools)
endif()
vtr_example(NAME async_io_first SOURCES examples/async_io_first.cpp examples/greet.hpp
  DEPS async-io uring executor pools OUTPUT examples/async_io_first.out)
vtr_example(NAME async_io_rude SOURCES examples/async_io_rude.cpp examples/greet.hpp
  DEPS async-io uring executor pools OUTPUT examples/async_io_rude.out)
vtr_example(NAME async_io_alarm SOURCES examples/async_io_alarm.cpp
  DEPS async-io uring executor pools OUTPUT examples/async_io_alarm.out)
vtr_example(NAME async_io_greet_test SOURCES examples/async_io_greet_test.cpp examples/greet.hpp
  DEPS async-io pools OUTPUT examples/async_io_greet_test.out FOOTPRINT async-io)
vtr_benchmark(NAME async_io_bench SOURCES benchmarks/async_io_bench.cpp DEPS async-io)
vtr_fuzz(NAME address_text_fuzz SOURCES fuzz/address_fuzz.cpp DEPS async-io
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
