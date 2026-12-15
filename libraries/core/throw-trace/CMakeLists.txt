cmake_minimum_required(VERSION 3.28)
project(vtr-throw-trace VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The stack trace of a thrown exception (decision 0105): find() and the ring. The capture
# is the link-time wrap of the runtime's throw, which only a program that links
# vtr::throw-trace-capture has; one that links this library alone (web's, for its error
# page) and calls find() fails to link (throw_trace_needs_capture), and one that never
# calls find() links none of it.
vtr_library(NAME throw-trace KIND portable SOURCES src/capture.cpp)

# The opt-in: a program linked with it sends every __cxa_throw through the capture. An
# image's runtime (libraries/core/cxxabi) is static: the linker's wrap is its one change.
# On Linux the program interposes on libstdc++.so's throw instead, so the standard
# library's own throws reach the capture too (hal/linux/throw-trace-linux, decision 0107
# item 7).
add_library(vtr_throw_trace_capture INTERFACE)
add_library(vtr::throw-trace-capture ALIAS vtr_throw_trace_capture)
if(VTR_FREESTANDING)
  target_link_libraries(vtr_throw_trace_capture INTERFACE vtr_throw_trace)
  target_link_options(vtr_throw_trace_capture INTERFACE
    LINKER:--wrap=__cxa_throw LINKER:--wrap=__cxa_allocate_exception)
else()
  vtr_require(throw-trace-linux)
  target_link_libraries(vtr_throw_trace_capture INTERFACE vtr_throw_trace_linux_capture)
endif()

vtr_test(NAME throw_trace_test SOURCES tests/throw_trace_test.cpp DEPS throw-trace core)
vtr_benchmark(NAME throw_trace_bench SOURCES benchmarks/throw_trace_bench.cpp
  DEPS throw-trace core)
# The example throws and prints its trace's addresses. That a program without the capture
# links none of it is web's gate (web_footprint_unused) and hello-web's.
vtr_example(NAME throw_trace_example SOURCES examples/throw_trace_example.cpp
  DEPS throw-trace core RUN FOOTPRINT throw-trace)
foreach(t throw_trace_test throw_trace_bench throw_trace_example)
  if(TARGET ${t})
    target_link_libraries(${t} PRIVATE vtr_throw_trace_capture)
  endif()
endforeach()

if(VTR_BUILD_TESTS AND TARGET throw_trace_test AND NOT VTR_FREESTANDING)
  # A program that calls find() without the capture does not link: the undefined name is
  # the allocation wrap's other end (src/capture.cpp, wrapped_allocation). Linked with
  # --gc-sections as every program is, so the wraps themselves (unreferenced) are dropped
  # and only find's own reference can fail the link.
  separate_arguments(probe_flags UNIX_COMMAND
    "${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}")
  add_test(NAME throw_trace_needs_capture COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
    ${probe_flags} -Wl,--gc-sections -I${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/throw_trace_needs_capture.cpp
    $<TARGET_FILE:vtr_throw_trace> -o${CMAKE_CURRENT_BINARY_DIR}/throw_trace_unwrapped)
  set_tests_properties(throw_trace_needs_capture PROPERTIES
    PASS_REGULAR_EXPRESSION "__real___cxa_allocate_exception"
    LABELS "build-target:throw_trace_test" TIMEOUT 60)
endif()
