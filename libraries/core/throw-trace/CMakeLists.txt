cmake_minimum_required(VERSION 3.28)
project(vtr-throw-trace VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The stack trace of a thrown exception (decision 0105): find() and the ring. The capture
# is the link-time wrap of the runtime's throw, which only a program that links
# vtr::throw-trace-capture has; one that links this library alone (web's, for its error
# page) and calls find() fails to link (throw_trace_needs_capture), and one that never
# calls find() links none of it.
# src/awaited.cpp is the wrap of coro's boundary (decision 0107 item 3): an archive member
# of its own, taken only by a program with the capture whose coroutines reach it.
#
# On Windows the C++ ABI is Microsoft's: causes are read from its layout, and the capture,
# find() with it, is hal/windows/throw-trace-windows (decision 0230).
set(throw_trace_abi src/capture.cpp src/causes.cpp)
if(WIN32)
  set(throw_trace_abi src/causes_microsoft.cpp)
endif()
vtr_library(NAME throw-trace KIND portable DEPS coro cxxabi
  SOURCES src/names.cpp src/awaited.cpp ${throw_trace_abi})
if(WIN32)
  add_library(vtr_throw_trace_capture INTERFACE)
  add_library(vtr::throw-trace-capture ALIAS vtr_throw_trace_capture)
  vtr_require(throw-trace-windows)
  target_link_libraries(vtr_throw_trace_capture INTERFACE vtr_throw_trace_windows_capture)
  target_link_options(vtr_throw_trace_capture INTERFACE LINKER:/wrap:vtr_coro_keep_exception)
  vtr_test(NAME throw_trace_test SOURCES tests/throw_trace_test.cpp DEPS throw-trace core)
  vtr_test(NAME throw_trace_awaited_test SOURCES tests/throw_trace_awaited_test.cpp
    DEPS throw-trace coro executor)
  vtr_test(NAME throw_trace_causes_test SOURCES tests/throw_trace_causes_test.cpp
    DEPS throw-trace core)
  vtr_test(NAME throw_trace_causes_microsoft_test
    SOURCES tests/throw_trace_causes_microsoft_test.cpp DEPS throw-trace)
  # The examples read their names from the program's file, which only the Linux build
  # appends; throw-trace-windows has an example of its own.
  foreach(t throw_trace_test throw_trace_awaited_test throw_trace_causes_test)
    if(TARGET ${t})
      target_link_libraries(${t} PRIVATE vtr_throw_trace_capture)
    endif()
  endforeach()
  return()
endif()

# The opt-in: a program linked with it sends every __cxa_throw through the capture. An
# image's runtime (libraries/core/cxxabi) is static: the linker's wrap is its one change.
# On Linux the program interposes on libstdc++.so's throw instead, so the standard
# library's own throws reach the capture too (hal/linux/throw-trace-linux, decision 0107
# item 7).
add_library(vtr_throw_trace_capture INTERFACE)
add_library(vtr::throw-trace-capture ALIAS vtr_throw_trace_capture)
# Every coroutine boundary (coro's vtr_coro_keep_exception) goes through the awaited
# part's writer, in an image and on Linux alike: both link coro statically.
target_link_options(vtr_throw_trace_capture INTERFACE LINKER:--wrap=vtr_coro_keep_exception)
if(VTR_FREESTANDING)
  target_link_libraries(vtr_throw_trace_capture INTERFACE vtr_throw_trace)
  target_link_options(vtr_throw_trace_capture INTERFACE
    LINKER:--wrap=__cxa_throw LINKER:--wrap=__cxa_allocate_exception)
else()
  vtr_require(throw-trace-linux)
  target_link_libraries(vtr_throw_trace_capture INTERFACE vtr_throw_trace_linux_capture)
endif()

vtr_test(NAME throw_trace_test SOURCES tests/throw_trace_test.cpp DEPS throw-trace core)
vtr_test(NAME throw_trace_awaited_test SOURCES tests/throw_trace_awaited_test.cpp
  DEPS throw-trace coro executor)
vtr_test(NAME throw_trace_causes_test SOURCES tests/throw_trace_causes_test.cpp
  DEPS throw-trace core)
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  add_library(vtr_throw_trace_image_test_capture OBJECT src/capture.cpp
    ../cxxabi/src/exception_slot.cpp)
  target_include_directories(vtr_throw_trace_image_test_capture PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(vtr_throw_trace_image_test_capture PRIVATE
    vtr_cxxabi vtr_warnings vtr_profile)
  target_compile_options(vtr_throw_trace_image_test_capture PRIVATE -ffreestanding)
  target_compile_definitions(vtr_throw_trace_image_test_capture PRIVATE VTR_ALLOC_MAX_CPUS=2)
  vtr_test(NAME throw_trace_image_test SOURCES tests/throw_trace_image_test.cpp
    $<TARGET_OBJECTS:vtr_throw_trace_image_test_capture> DEPS throw-trace cxxabi)
endif()
# The name table's reader on the table tools/image-builder/trace_names.py writes: no
# capture (a program that names frames need not trace throws).
vtr_test(NAME throw_trace_names_test SOURCES tests/throw_trace_names_test.cpp DEPS throw-trace)
if(TARGET throw_trace_names_test)
  set(names_fixture ${CMAKE_CURRENT_BINARY_DIR}/trace_names_fixture.bin)
  add_custom_command(OUTPUT ${names_fixture}
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/image-builder/trace_names.py
            --fixture ${names_fixture}
    DEPENDS ${VTR_ROOT}/tools/image-builder/trace_names.py VERBATIM)
  add_custom_target(throw_trace_names_fixture DEPENDS ${names_fixture})
  add_dependencies(throw_trace_names_test throw_trace_names_fixture)
  target_compile_definitions(throw_trace_names_test PRIVATE
    VTR_TRACE_NAMES_FIXTURE="${names_fixture}")
endif()
vtr_fuzz(NAME throw_trace_names_fuzz SOURCES fuzz/names_fuzz.cpp DEPS throw-trace
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME throw_trace_bench SOURCES benchmarks/throw_trace_bench.cpp
  DEPS throw-trace core)
# The examples name their own functions, from the table vtr_trace_names appends. That a
# program without the capture links none of it is web's gate (web_footprint_unused) and
# hello-web's.
vtr_example(NAME throw_trace_example SOURCES examples/throw_trace_example.cpp
  examples/print_trace.hpp DEPS throw-trace core
  OUTPUT examples/throw_trace_example.out FOOTPRINT throw-trace)
vtr_example(NAME throw_trace_awaited SOURCES examples/throw_trace_awaited.cpp
  examples/print_trace.hpp DEPS throw-trace coro
  OUTPUT examples/throw_trace_awaited.out)
vtr_example(NAME throw_trace_uncaught SOURCES examples/throw_trace_uncaught.cpp
  examples/print_trace.hpp DEPS throw-trace core
  OUTPUT examples/throw_trace_uncaught.out DRIVER examples/throw_trace_uncaught.py)
set(examples throw_trace_example throw_trace_awaited throw_trace_uncaught)
foreach(t throw_trace_test throw_trace_awaited_test throw_trace_causes_test throw_trace_bench
    ${examples})
  if(TARGET ${t})
    target_link_libraries(${t} PRIVATE vtr_throw_trace_capture)
  endif()
endforeach()
foreach(t IN LISTS examples)
  if(TARGET ${t})
    vtr_trace_names(TARGET ${t} APP_SOURCES examples/${t}.cpp)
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
  set_property(TEST throw_trace_needs_capture APPEND PROPERTY LABELS
    "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/throw_trace_needs_capture.cpp")
  set_tests_properties(throw_trace_needs_capture PROPERTIES
    PASS_REGULAR_EXPRESSION "__real___cxa_allocate_exception"
    TIMEOUT 60)
  set_property(TEST throw_trace_needs_capture APPEND PROPERTY LABELS "build-target:throw_trace_test")
endif()
