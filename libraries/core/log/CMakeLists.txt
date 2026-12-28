cmake_minimum_required(VERSION 3.28)
project(vtr-log VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME log KIND portable HEADER_ONLY DEPS core time coro async-io charconv)
vtr_test(NAME log_test SOURCES tests/log_test.cpp DEPS log)
vtr_test(NAME log_text_test SOURCES tests/log_text_test.cpp DEPS log)
vtr_test(NAME log_drain_test SOURCES tests/log_drain_test.cpp DEPS log executor)
vtr_test(NAME log_paced_test SOURCES tests/log_paced_test.cpp DEPS log executor)
vtr_test(NAME log_queued_test SOURCES tests/log_queued_test.cpp DEPS log executor)
vtr_test(NAME log_cores_test SOURCES tests/log_cores_test.cpp DEPS log)
vtr_test(NAME log_operation_test SOURCES tests/log_operation_test.cpp DEPS log)
vtr_test(NAME log_wait_test SOURCES tests/log_wait_test.cpp DEPS log)
vtr_test(NAME log_gnu_test SOURCES tests/log_gnu_test.cpp DEPS log)
if(TARGET log_gnu_test)
  set_target_properties(log_gnu_test PROPERTIES CXX_EXTENSIONS ON)
endif()
# A malformed message template, or a call with the wrong number of arguments, must not
# compile: each case is compiled and must fail with the library's own diagnostic (case 0,
# well-formed, must compile).
if(VTR_COMPILE_TESTS)
  set(log_refused_includes "")
  foreach(d core/log core/core core/time core/coro core/allocators io/async-io core/buffer core/charconv)
    list(APPEND log_refused_includes -I${VTR_ROOT}/libraries/${d}/include)
  endforeach()
  foreach(n 0 1 2 3 4 5 6 7 8 9)
    add_test(NAME log_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
      -DVTR_CASE=${n} ${log_refused_includes} ${CMAKE_CURRENT_SOURCE_DIR}/tests/log_refused.cpp)
    set_property(TEST log_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/log_refused.cpp")
    set_property(TEST log_refused_${n} APPEND PROPERTY LABELS build-nothing)
    set_tests_properties(log_refused_${n} PROPERTIES TIMEOUT 60)
    if(n EQUAL 7)
      set_tests_properties(log_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "one argument per \\{placeholder\\}")
    elseif(n EQUAL 9)
      set_tests_properties(log_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "below Config::level_slots")
    elseif(NOT n EQUAL 0)
      set_tests_properties(log_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "malformed_message_template")
    endif()
  endforeach()
endif()
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  # Strict pay-for-use (decision 0108 item 22): a call site whose level or category is
  # compiled out, or whose logger has no sink, is no larger than an empty function, with
  # the preset's own flags (tests/log_footprint_probe.cpp). Every preset optimizes (-Og
  # up); a build with no build type is -O0, where even an always_inline call stores its
  # arguments, so the probe is compiled at -Og at least there.
  add_library(log_footprint_probe OBJECT tests/log_footprint_probe.cpp)
  if(NOT CMAKE_BUILD_TYPE)
    target_compile_options(log_footprint_probe PRIVATE -Og)
  endif()
  target_link_libraries(log_footprint_probe PRIVATE vtr_log vtr_warnings vtr_profile)
  add_test(NAME log_call_site_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_OBJECTS:log_footprint_probe>
    --no-larger "probe_level_compiled_out" "probe_empty"
    --no-larger "probe_category_compiled_out" "probe_empty"
    --no-larger "probe_no_sink" "probe_empty"
    --no-larger "probe_operation_compiled_out" "probe_empty")
  set_tests_properties(log_call_site_footprint PROPERTIES
    LABELS "footprint;build-target:log_footprint_probe" TIMEOUT 60)
endif()
vtr_fuzz(NAME log_text_fuzz SOURCES fuzz/text_fuzz.cpp DEPS log CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME log_bench SOURCES benchmarks/log_bench.cpp DEPS log)
vtr_example(NAME log_example SOURCES examples/log_example.cpp DEPS log
  OUTPUT examples/log_example.out FOOTPRINT log)
vtr_example(NAME log_greenhouse SOURCES examples/log_greenhouse.cpp examples/greenhouse.hpp
  DEPS log simulation OUTPUT examples/log_greenhouse.out)
vtr_example(NAME log_gardener SOURCES examples/log_gardener.cpp DEPS log
  OUTPUT examples/log_gardener.out)
vtr_example(NAME log_threads SOURCES examples/log_threads.cpp DEPS log
  OUTPUT examples/log_threads.out)
vtr_example(NAME log_visitors SOURCES examples/log_visitors.cpp DEPS log
  OUTPUT examples/log_visitors.out)
vtr_example(NAME log_greenhouse_test SOURCES examples/log_greenhouse_test.cpp DEPS log
  OUTPUT examples/log_greenhouse_test.out)
vtr_example(NAME log_watering SOURCES examples/log_watering.cpp DEPS log
  OUTPUT examples/log_watering.out)
