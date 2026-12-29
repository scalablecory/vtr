cmake_minimum_required(VERSION 3.28)
project(vtr-sync VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# One source: the threads of mailbox.hpp and workers.hpp, out of line because <thread> and
# <mutex> are heavy. An image has no such threads, and there the library is its headers.
if(VTR_FREESTANDING)
  vtr_library(NAME sync KIND portable HEADER_ONLY DEPS executor)
else()
  vtr_library(NAME sync KIND portable DEPS executor SOURCES src/threads.cpp)
endif()
vtr_test(NAME sync_mailbox_test SOURCES tests/sync_mailbox_test.cpp DEPS sync)
vtr_test(NAME sync_workers_test SOURCES tests/sync_workers_test.cpp DEPS sync)
vtr_test(NAME sync_machines_test SOURCES tests/sync_machines_test.cpp
  DEPS sync simulation net-system network-testing)
vtr_test(NAME sync_mail_model_test SOURCES tests/sync_mail_model_test.cpp DEPS sync
  TIMEOUT 60 SHARDS 3)
if(TARGET sync_mail_model_test)
  target_compile_options(sync_mail_model_test PRIVATE -O2) # as sync_rings_test
  if(CMAKE_CXX_FLAGS MATCHES "-fsanitize")
    target_compile_definitions(sync_mail_model_test PRIVATE VTR_PREEMPTIONS=1)
  endif()
endif()
vtr_test(NAME sync_guarded_test SOURCES tests/sync_guarded_test.cpp DEPS sync)
# The same as below for sync::guarded (tests/sync_guarded_refused.cpp).
if(TARGET sync_guarded_test AND VTR_COMPILE_TESTS)
  set(guarded_flags ${CMAKE_CURRENT_BINARY_DIR}/sync_guarded_flags.rsp)
  set(guarded_definitions "$<TARGET_PROPERTY:sync_guarded_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${guarded_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:sync_guarded_test,INCLUDE_DIRECTORIES>,\n-I>\n$<$<BOOL:${guarded_definitions}>:-D$<JOIN:${guarded_definitions},\n-D>>\n")
  set(guarded_expect ""
    "Return a copy, or do the work inside"
    "Return a copy, or do the work inside"
    "Return a copy, or do the work inside"
    "Return a copy, or do the work inside"
    "the function of with.. is no coroutine"
    "no matching function for call to .*invoke"
    "no member named"
    "deleted"
    "what nobody changes needs no guard")
  foreach(n RANGE 9)
    add_test(NAME sync_guarded_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${guarded_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/sync_guarded_refused.cpp)
    set_tests_properties(sync_guarded_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/sync_guarded_refused.cpp")
    if(NOT n EQUAL 0)
      list(GET guarded_expect ${n} expect)
      set_tests_properties(sync_guarded_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION
        "${expect}")
    endif()
  endforeach()
endif()
# What is written wrongly with a mailbox or workers (tests/sync_threads_refused.cpp), with the
# words that each refusal has; case 0 compiles. GCC warns after the syntax check, so it is a
# real compilation.
if(TARGET sync_workers_test AND VTR_COMPILE_TESTS)
  set(threads_flags ${CMAKE_CURRENT_BINARY_DIR}/sync_threads_flags.rsp)
  set(threads_definitions "$<TARGET_PROPERTY:sync_workers_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${threads_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:sync_workers_test,INCLUDE_DIRECTORIES>,\n-I>\n$<$<BOOL:${threads_definitions}>:-D$<JOIN:${threads_definitions},\n-D>>\n")
  set(threads_expect ""
    "run takes something to call"
    "unused-(value|result)|nodiscard"
    "a job is no coroutine"
    "gives its answer by value"
    "must be movable"
    "the function captures nothing"
    "only point to"
    "only point to"
    "a pointer to text"
    "belong to the loop"
    "takes them by value"
    "unused-result|nodiscard"
    "could not convert|not contextually convertible"
    "deleted|use of deleted function|call to implicitly-deleted|no matching"
    "another thread cannot wake this machine"
    "another thread cannot wake this"
    "the work takes the sender"
    "Pass a std::array"
    "Pass a std::array"
    "a pointer to text"
    "an error of its own"
    "an error of its own"
    "exec::program& here"
    "exec::program& here")
  foreach(n RANGE 24)
    add_test(NAME sync_threads_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -Wall
      -Werror -c -o ${CMAKE_CURRENT_BINARY_DIR}/sync_threads_refused_${n}.o -DVTR_CASE=${n}
      @${threads_flags} ${CMAKE_CURRENT_SOURCE_DIR}/tests/sync_threads_refused.cpp)
    set_tests_properties(sync_threads_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/sync_threads_refused.cpp")
    if(NOT n EQUAL 0)
      list(GET threads_expect ${n} expect)
      set_tests_properties(sync_threads_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION
        "${expect}")
    endif()
  endforeach()
endif()
# A system that has no thread left: the test takes the place of pthread_create, which the
# sanitizers do too.
if(NOT WIN32 AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  vtr_test(NAME sync_no_thread_test SOURCES tests/sync_no_thread_test.cpp DEPS sync)
endif()
vtr_test(NAME sync_test SOURCES tests/sync_test.cpp DEPS sync simulation)
vtr_test(NAME sync_take_test SOURCES tests/sync_take_test.cpp DEPS sync simulation)
# A dropped lock, turn or answer of a send is a warning (tests/sync_dropped.cpp; case 0, which
# uses each, compiles). It takes a real compilation: GCC warns after the syntax check. The
# include directories and definitions are sync_take_test's, in a response file.
if(TARGET sync_take_test AND VTR_COMPILE_TESTS)
  set(sync_dropped_flags ${CMAKE_CURRENT_BINARY_DIR}/sync_dropped_flags.rsp)
  set(sync_dropped_includes "$<TARGET_PROPERTY:sync_take_test,INCLUDE_DIRECTORIES>")
  set(sync_dropped_definitions "$<TARGET_PROPERTY:sync_take_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${sync_dropped_flags} CONTENT
    "-I$<JOIN:${sync_dropped_includes},\n-I>\n$<$<BOOL:${sync_dropped_definitions}>:-D$<JOIN:${sync_dropped_definitions},\n-D>>\n")
  foreach(n RANGE 0 4) # 4: a channel of values whose move may throw, which is an error
    add_test(NAME sync_dropped_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -Wall -Werror
      -c -o ${CMAKE_CURRENT_BINARY_DIR}/sync_dropped_${n}.o -DVTR_CASE=${n}
      @${sync_dropped_flags} ${CMAKE_CURRENT_SOURCE_DIR}/tests/sync_dropped.cpp)
    set_property(TEST sync_dropped_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/sync_dropped.cpp" build-nothing)
    set_tests_properties(sync_dropped_${n} PROPERTIES TIMEOUT 60)
    if(n EQUAL 4)
      set_tests_properties(sync_dropped_${n} PROPERTIES PASS_REGULAR_EXPRESSION
        "their move must be noexcept")
    elseif(NOT n EQUAL 0)
      set_tests_properties(sync_dropped_${n} PROPERTIES PASS_REGULAR_EXPRESSION
        "Werror[=,]-?W?unused-result")
    endif()
  endforeach()
endif()
# Three shards (sync_rings_test_1 to _3), so that the model's two largest searches (mpsc
# and the wake flag) run in different tests: under TSan the whole binary took over a
# minute at load 16 (2026-12-13).
vtr_test(NAME sync_rings_test SOURCES tests/rings_test.cpp DEPS sync TIMEOUT 60 SHARDS 3)
if(TARGET sync_rings_test)
  # The model checker (vtr/testing/model.hpp) replays over a hundred thousand
  # schedules, each step a fiber switch: optimized in every preset, debug included (the
  # code under test is header-only and compiled here too). 7 s on linux-gcc, 15 s on
  # linux-asan.
  target_compile_options(sync_rings_test PRIVATE -O2)
endif()
# The model checker itself: that it finds what it is there to find.
vtr_test(NAME sync_model_test SOURCES tests/sync_model_test.cpp DEPS sync)
# The examples run on the simulator's clock, so that their times are the same in each run.
vtr_example(NAME sync_example SOURCES examples/sync_example.cpp DEPS sync simulation
  OUTPUT examples/sync_example.out)
vtr_example(NAME sync_scanner SOURCES examples/sync_scanner.cpp DEPS sync simulation
  OUTPUT examples/sync_scanner.out)
vtr_example(NAME sync_printer SOURCES examples/sync_printer.cpp examples/printer.hpp
  DEPS sync simulation OUTPUT examples/sync_printer.out)
vtr_example(NAME sync_printer_test SOURCES examples/sync_printer_test.cpp
  DEPS sync simulation OUTPUT examples/sync_printer_test.out)
vtr_example(NAME sync_phone SOURCES examples/sync_phone.cpp DEPS sync simulation
  OUTPUT examples/sync_phone.out FOOTPRINT sync)
vtr_example(NAME sync_levels SOURCES examples/sync_levels.cpp DEPS sync
  OUTPUT examples/sync_levels.out)
# Real threads: a keyboard, a folder of photos, a drive that does not answer.
vtr_example(NAME sync_kitchen SOURCES examples/sync_kitchen.cpp examples/kitchen.hpp DEPS sync
  OUTPUT examples/sync_kitchen.out DRIVER examples/sync_kitchen.py)
vtr_example(NAME sync_kitchen_test SOURCES examples/sync_kitchen_test.cpp examples/kitchen.hpp
  DEPS sync simulation OUTPUT examples/sync_kitchen_test.out)
if(WIN32) # their scripts make a link and a named pipe, which a user there cannot
  vtr_example(NAME sync_twins SOURCES examples/sync_twins.cpp DEPS sync crypto)
  vtr_example(NAME sync_drive SOURCES examples/sync_drive.cpp DEPS sync)
else()
  vtr_example(NAME sync_twins SOURCES examples/sync_twins.cpp DEPS sync crypto
    OUTPUT examples/sync_twins.out DRIVER examples/sync_twins.py)
  vtr_example(NAME sync_drive SOURCES examples/sync_drive.cpp DEPS sync
    OUTPUT examples/sync_drive.out DRIVER examples/sync_drive.py)
endif()
vtr_benchmark(NAME sync_bench SOURCES benchmarks/sync_bench.cpp DEPS sync)
