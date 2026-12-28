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
#
# src/print.cpp prints a trace (decision 0257): the text is the same everywhere, and what
# names an address and takes a line comes with the capture (vtr/throw_trace/printer.hpp).
set(throw_trace_abi src/capture.cpp src/causes.cpp src/places.cpp)
if(WIN32)
  set(throw_trace_abi src/causes_microsoft.cpp)
elseif(VTR_FREESTANDING)
  list(APPEND throw_trace_abi src/image.cpp)
endif()
# src/current.cpp prints a panic's coroutines with the full tier (VTR_ASYNC_FRAMES, decision 0107
# item 4), which the capture links (below).
if(VTR_ASYNC_FRAMES AND NOT WIN32)
  list(APPEND throw_trace_abi src/current.cpp)
endif()
vtr_library(NAME throw-trace KIND portable DEPS coro cxxabi
  SOURCES src/names.cpp src/lines.cpp src/numbers.cpp src/print.cpp src/uncaught.cpp src/awaited.cpp
    ${throw_trace_abi})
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
  vtr_test(NAME throw_trace_print_test SOURCES tests/throw_trace_print_test.cpp
    DEPS throw-trace coro)
  # throw_trace_uncaught is built and not run: the way Windows ends it can open a window
  # (throw_trace_print_test does the same in processes that open none). throw-trace-windows has
  # throw_trace_example's story.
  vtr_example(NAME throw_trace_awaited SOURCES examples/throw_trace_awaited.cpp
    DEPS throw-trace coro OUTPUT examples/throw_trace_awaited.windows.out
    DRIVER examples/on_terminal.py)
  vtr_example(NAME throw_trace_uncaught SOURCES examples/throw_trace_uncaught.cpp
    DEPS throw-trace)
  foreach(t throw_trace_test throw_trace_awaited_test throw_trace_causes_test)
    if(TARGET ${t})
      target_link_libraries(${t} PRIVATE vtr_throw_trace_capture)
    endif()
  endforeach()
  foreach(t throw_trace_print_test throw_trace_awaited throw_trace_uncaught)
    if(TARGET ${t})
      vtr_throw_trace(${t})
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
# With the full tier a panic prints its coroutines: the weak reference in vtr::panic (hosted) or
# the platform's panic handler (an image) finds src/current.cpp, which this pulls in.
if(VTR_ASYNC_FRAMES)
  target_link_options(vtr_throw_trace_capture INTERFACE LINKER:-u,vtr_panic_async_trace)
endif()
if(VTR_FREESTANDING)
  target_link_libraries(vtr_throw_trace_capture INTERFACE vtr_throw_trace)
  target_link_options(vtr_throw_trace_capture INTERFACE
    LINKER:--wrap=__cxa_throw LINKER:--wrap=__cxa_allocate_exception
    LINKER:--wrap=vtr_exception_take LINKER:--wrap=vtr_exception_give)
else()
  vtr_require(throw-trace-linux)
  target_link_libraries(vtr_throw_trace_capture INTERFACE vtr_throw_trace_linux_capture)
endif()

vtr_test(NAME throw_trace_test SOURCES tests/throw_trace_test.cpp DEPS throw-trace core)
vtr_test(NAME throw_trace_awaited_test SOURCES tests/throw_trace_awaited_test.cpp
  DEPS throw-trace coro executor)
vtr_test(NAME throw_trace_causes_test SOURCES tests/throw_trace_causes_test.cpp
  DEPS throw-trace core)
vtr_test(NAME throw_trace_print_test SOURCES tests/throw_trace_print_test.cpp
  DEPS throw-trace coro)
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
# The line table's, the same way.
vtr_test(NAME throw_trace_lines_test SOURCES tests/throw_trace_lines_test.cpp DEPS throw-trace)
if(TARGET throw_trace_names_test)
  set(names_fixture ${CMAKE_CURRENT_BINARY_DIR}/trace_names_fixture.bin)
  set(lines_fixture ${CMAKE_CURRENT_BINARY_DIR}/trace_lines_fixture.bin)
  add_custom_command(OUTPUT ${names_fixture} ${lines_fixture}
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/image-builder/trace_names.py
            --fixture ${names_fixture}
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/image-builder/trace_names.py
            --fixture-lines ${lines_fixture}
    DEPENDS ${VTR_ROOT}/tools/image-builder/trace_names.py VERBATIM)
  add_custom_target(throw_trace_names_fixture DEPENDS ${names_fixture} ${lines_fixture})
  add_dependencies(throw_trace_names_test throw_trace_names_fixture)
  add_dependencies(throw_trace_lines_test throw_trace_names_fixture)
  # The bench's table too: 2,618 functions of random sizes, each looked up.
  set(names_random ${CMAKE_CURRENT_BINARY_DIR}/trace_names_random.bin)
  add_custom_command(OUTPUT ${names_random}
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/image-builder/trace_names.py
            --fixture-bench ${names_random}
    DEPENDS ${VTR_ROOT}/tools/image-builder/trace_names.py VERBATIM)
  add_custom_target(throw_trace_names_random DEPENDS ${names_random})
  add_dependencies(throw_trace_names_test throw_trace_names_random)
  target_compile_definitions(throw_trace_names_test PRIVATE
    VTR_TRACE_NAMES_FIXTURE="${names_fixture}" VTR_TRACE_NAMES_RANDOM="${names_random}")
  target_compile_definitions(throw_trace_lines_test PRIVATE
    VTR_TRACE_LINES_FIXTURE="${lines_fixture}")
endif()
vtr_fuzz(NAME throw_trace_names_fuzz SOURCES fuzz/names_fuzz.cpp DEPS throw-trace
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME throw_trace_lines_fuzz SOURCES fuzz/lines_fuzz.cpp DEPS throw-trace
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/lines_corpus)
vtr_benchmark(NAME throw_trace_bench SOURCES benchmarks/throw_trace_bench.cpp
  DEPS throw-trace core)
# Its name lookups read a table of hello_web's size that trace_names.py writes.
if(TARGET throw_trace_bench)
  set(bench_fixture ${CMAKE_CURRENT_BINARY_DIR}/trace_names_bench.bin)
  add_custom_command(OUTPUT ${bench_fixture}
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/image-builder/trace_names.py
            --fixture-bench ${bench_fixture}
    DEPENDS ${VTR_ROOT}/tools/image-builder/trace_names.py VERBATIM)
  add_custom_target(throw_trace_bench_fixture DEPENDS ${bench_fixture})
  add_dependencies(throw_trace_bench throw_trace_bench_fixture)
  target_compile_definitions(throw_trace_bench PRIVATE
    VTR_TRACE_NAMES_BENCH="${bench_fixture}")
endif()
# The examples name their own functions, from the table vtr_trace_names appends. That a
# program without the capture links none of it is web's gate (web_footprint_unused) and
# hello-web's. The bakery's CMakeLists.txt is among the sources so that the guide's check
# finds a test for it: that is consumer_traced (tests/consumer), which builds this source with
# it. Nothing compiles it here.
vtr_example(NAME throw_trace_example
  SOURCES examples/throw_trace_example.cpp examples/bakery/CMakeLists.txt
  DEPS throw-trace OUTPUT examples/throw_trace_example.out DRIVER examples/on_terminal.py
  FOOTPRINT throw-trace)
# With the full tier (on wherever this runs) each waiting task has its await's line. An optimizing
# Clang makes the two awaits of price_of in bill one call, whose line is none; linux-asan's
# optimizes less and keeps it, so Clang's output leaves bill's line open.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  set(awaited_output examples/throw_trace_awaited.clang.out)
else()
  set(awaited_output examples/throw_trace_awaited.out)
endif()
vtr_example(NAME throw_trace_awaited SOURCES examples/throw_trace_awaited.cpp
  DEPS throw-trace coro OUTPUT ${awaited_output} DRIVER examples/on_terminal.py)
vtr_example(NAME throw_trace_uncaught SOURCES examples/throw_trace_uncaught.cpp
  DEPS throw-trace OUTPUT examples/throw_trace_uncaught.out DRIVER examples/on_terminal.py)
foreach(t throw_trace_test throw_trace_awaited_test throw_trace_causes_test throw_trace_bench)
  if(TARGET ${t})
    target_link_libraries(${t} PRIVATE vtr_throw_trace_capture)
  endif()
endforeach()
foreach(t throw_trace_print_test throw_trace_example throw_trace_awaited throw_trace_uncaught)
  if(TARGET ${t})
    vtr_throw_trace(${t})
  endif()
endforeach()

if(VTR_BUILD_TESTS AND TARGET throw_trace_test AND NOT VTR_FREESTANDING)
  # A program that calls find() without the capture does not link: the undefined name is
  # the allocation wrap's other end (src/capture.cpp, wrapped_allocation). Linked with
  # --gc-sections as every program is, so the wraps themselves (unreferenced) are dropped
  # and only find's own reference can fail the link.
  separate_arguments(probe_flags UNIX_COMMAND
    "${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}")
  # A cross preset names its target in CMAKE_CXX_COMPILER_TARGET, which CMake puts on its
  # own compile lines and not in CMAKE_CXX_FLAGS: the probe links the preset's archive, so
  # it compiles for the same target.
  set(probe_target "")
  if(CMAKE_CXX_COMPILER_TARGET)
    set(probe_target --target=${CMAKE_CXX_COMPILER_TARGET})
  endif()
  add_test(NAME throw_trace_needs_capture COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
    ${probe_target} ${probe_flags} -Wl,--gc-sections -I${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/throw_trace_needs_capture.cpp
    $<TARGET_FILE:vtr_throw_trace> -o${CMAKE_CURRENT_BINARY_DIR}/throw_trace_unwrapped)
  set_property(TEST throw_trace_needs_capture APPEND PROPERTY LABELS
    "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/throw_trace_needs_capture.cpp")
  set_tests_properties(throw_trace_needs_capture PROPERTIES
    PASS_REGULAR_EXPRESSION "__real___cxa_allocate_exception"
    TIMEOUT 60)
  set_property(TEST throw_trace_needs_capture APPEND PROPERTY LABELS "build-target:throw_trace_test")
endif()
