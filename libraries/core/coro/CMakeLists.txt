cmake_minimum_required(VERSION 3.28)
project(vtr-coro VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# async_frame.cpp: the boundary every promise's unhandled_exception calls
# (vtr_coro_keep_exception, async_frame.hpp), out of line so throw-trace's capture wraps it.
# callback.cpp: the table behind vtr::callback, which only a program that uses it links.
vtr_library(NAME coro KIND portable DEPS core allocators
  SOURCES src/async_frame.cpp src/callback.cpp)
vtr_test(NAME coro_test SOURCES tests/coro_test.cpp DEPS coro)
vtr_test(NAME coro_when_all_results_test SOURCES tests/coro_when_all_results_test.cpp DEPS coro)
vtr_test(NAME coro_when_all_range_test SOURCES tests/coro_when_all_range_test.cpp DEPS coro)
vtr_test(NAME coro_callback_test SOURCES tests/coro_callback_test.cpp DEPS coro)
vtr_test(NAME coro_start_test SOURCES tests/coro_start_test.cpp DEPS coro)
vtr_test(NAME coro_lifetime_test SOURCES tests/coro_lifetime_test.cpp DEPS coro)
vtr_test(NAME coro_exception_test SOURCES tests/coro_exception_test.cpp DEPS coro)
vtr_test(NAME coro_elide_test SOURCES tests/coro_elide_test.cpp DEPS coro)
vtr_test(NAME coro_refused_test SOURCES tests/coro_refused_test.cpp DEPS coro)
if(TARGET coro_refused_test)
  # It brings a page source that refuses, in place of the build's, and the default pool has
  # to use that one under the sanitizers as well.
  set_target_properties(coro_refused_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(coro_refused_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
vtr_test(NAME coro_refuse_nth_test SOURCES tests/coro_refuse_nth_test.cpp DEPS coro REFUSES_NTH)
# Something that is no allocator, named for a coroutine's frame, must not compile, and the
# message says what it lacks (tests/coro_frames_refused.cpp; case 0, allocators, compiles).
# The include directories and definitions are coro_test's, in a response file.
if(TARGET coro_test AND VTR_COMPILE_TESTS)
  set(coro_refused_flags ${CMAKE_CURRENT_BINARY_DIR}/coro_frames_refused_flags.rsp)
  set(coro_refused_includes "$<TARGET_PROPERTY:coro_test,INCLUDE_DIRECTORIES>")
  set(coro_refused_definitions "$<TARGET_PROPERTY:coro_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${coro_refused_flags} CONTENT
    "-I$<JOIN:${coro_refused_includes},\n-I>\n$<$<BOOL:${coro_refused_definitions}>:-D$<JOIN:${coro_refused_definitions},\n-D>>\n")
  set(coro_refused_expect "compiles"
    "frame allocator lacks void deallocate" # an arena's shape: a free coroutine
    "frame allocator lacks void deallocate" # a member coroutine
    "frame allocator lacks void deallocate" # from coroutine_frame_allocator
    "frame allocator lacks void. allocate"
    "has an allocate that is not noexcept"
    "has a deallocate that is not noexcept"
    "coroutine_frame_allocator.. is not noexcept"
    "returns a stateful allocator by value"
    "promise cannot call coroutine_frame_allocator" # a private one
    "promise cannot call coroutine_frame_allocator" # one with an argument
    "promise cannot call coroutine_frame_allocator") # one whose constraint is not met
  foreach(n RANGE 0 11)
    add_test(NAME coro_frames_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${coro_refused_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/coro_frames_refused.cpp)
    set_property(TEST coro_frames_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/coro_frames_refused.cpp")
    set_property(TEST coro_frames_refused_${n} APPEND PROPERTY LABELS build-nothing)
    set_tests_properties(coro_frames_refused_${n} PROPERTIES TIMEOUT 60)
    if(NOT n EQUAL 0)
      list(GET coro_refused_expect ${n} expect)
      set_tests_properties(coro_frames_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION
        "${expect}")
    endif()
  endforeach()
endif()
vtr_benchmark(NAME coro_bench SOURCES benchmarks/coro_bench.cpp DEPS coro)
vtr_example(NAME coro_example SOURCES examples/coro_example.cpp DEPS coro
  OUTPUT examples/coro_example.out FOOTPRINT coro)
vtr_example(NAME coro_memory SOURCES examples/coro_memory.cpp DEPS coro
  OUTPUT examples/coro_memory.out)
vtr_example(NAME coro_basket SOURCES examples/coro_basket.cpp examples/event_loop.hpp DEPS coro
  OUTPUT examples/coro_basket.out)
vtr_example(NAME coro_errors SOURCES examples/coro_errors.cpp examples/event_loop.hpp DEPS coro
  OUTPUT examples/coro_errors.out)
vtr_example(NAME coro_give_up SOURCES examples/coro_give_up.cpp examples/event_loop.hpp DEPS coro
  OUTPUT examples/coro_give_up.out)
vtr_example(NAME coro_page_test SOURCES examples/coro_page_test.cpp DEPS coro
  OUTPUT examples/coro_page_test.out)
vtr_example(NAME coro_refusals SOURCES examples/coro_refusals.cpp DEPS coro
  OUTPUT examples/coro_refusals.out)

# What a program without throw-trace's capture pays for the async frame header, as
# linux-gcc and linux-clang build it: the frames of the detached starter and of when_all's
# children, with and without a result, in coro_elide_test against tests/frames.json (no header,
# decision 0107 item 1), and no out-of-line checking await_suspend<P> (always inline; GCC at -Og
# would otherwise keep one per caller type).
set(coro_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(coro_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(coro_frames_key "Clang-RelWithDebInfo")
endif()
# The same two builds' frame bytes and allocations, which the guide shows; others only run it.
set(coro_cost_output RUN)
if(NOT CMAKE_CXX_FLAGS AND coro_frames_key STREQUAL "GNU-Debug")
  set(coro_cost_output OUTPUT examples/coro_cost.gcc.out)
elseif(NOT CMAKE_CXX_FLAGS AND coro_frames_key STREQUAL "Clang-RelWithDebInfo")
  set(coro_cost_output OUTPUT examples/coro_cost.clang.out)
endif()
vtr_example(NAME coro_cost SOURCES examples/coro_cost.cpp DEPS coro ${coro_cost_output})
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND coro_frames_key)
  add_test(NAME coro_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:coro_elide_test> ${coro_frames_key})
  set_tests_properties(coro_frames PROPERTIES LABELS "build-target:coro_elide_test" TIMEOUT 60
    SKIP_RETURN_CODE 77)
  # coro_exception_test awaits tasks and a when_all from tasks.
  add_test(NAME coro_inline_awaits COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:coro_exception_test>
    --forbid "::await_suspend<")
  set_tests_properties(coro_inline_awaits PROPERTIES
    LABELS "build-target:coro_exception_test" TIMEOUT 60)
endif()

# The same coro built without the full tier where the build has it (VTR_ASYNC_FRAMES, which
# vtr_profile defines for every target): its sources compiled into the test with the macro
# undefined, so no file of the program sees the header with `outer` and `site`. Its suites and
# the frames check against tests/frames.json's keys without -async keep the path that the
# microcontrollers and Windows take running here.
if(VTR_ASYNC_FRAMES AND NOT WIN32)
  vtr_test(NAME coro_off_test DEPS core allocators SOURCES tests/coro_test.cpp
    tests/coro_exception_test.cpp tests/coro_elide_test.cpp src/async_frame.cpp src/callback.cpp)
  if(TARGET coro_off_test)
    target_include_directories(coro_off_test PRIVATE include)
    target_compile_options(coro_off_test PRIVATE -UVTR_ASYNC_FRAMES)
    if(NOT CMAKE_CXX_FLAGS AND coro_frames_key)
      add_test(NAME coro_off_frames COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/frames/frames.py check ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json
        $<TARGET_FILE:coro_off_test> ${coro_frames_key})
      set_tests_properties(coro_off_frames PROPERTIES LABELS "build-target:coro_off_test"
        TIMEOUT 60 SKIP_RETURN_CODE 77)
    endif()
    # That it is built without: none of the full tier's code (the current frame, the await's
    # out-of-line part) is in it.
    add_test(NAME coro_off_none COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:coro_off_test>
      --forbid "vtr_async_")
    set_tests_properties(coro_off_none PROPERTIES LABELS "build-target:coro_off_test" TIMEOUT 60)
  endif()
endif()
