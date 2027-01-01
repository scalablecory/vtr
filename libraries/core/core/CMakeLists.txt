cmake_minimum_required(VERSION 3.28)
project(vtr-core VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME core KIND portable HEADER_ONLY)
vtr_test(NAME core_test SOURCES tests/core_test.cpp DEPS core)
vtr_test(NAME core_intrusive_test SOURCES tests/core_intrusive_test.cpp DEPS core)
vtr_test(NAME core_failure_test SOURCES tests/core_failure_test.cpp DEPS core)
vtr_test(NAME core_failure_note_test SOURCES tests/core_failure_note_test.cpp DEPS core)
vtr_test(NAME core_bytes_test SOURCES tests/core_bytes_test.cpp DEPS core)
vtr_test(NAME core_output_test SOURCES tests/core_output_test.cpp DEPS core)
vtr_test(NAME core_out_of_memory_test SOURCES tests/core_out_of_memory_test.cpp DEPS core)
if(TARGET core_bytes_test AND VTR_COMPILE_TESTS)
  # What a header refuses does not compile and says why: tests/<name>.cpp, whose case 0 is
  # what it takes and compiles, and whose case N gives the Nth of the texts.
  function(core_refuses name)
    set(source ${CMAKE_CURRENT_SOURCE_DIR}/tests/${name}.cpp)
    set(n 0)
    foreach(expect IN ITEMS "" ${ARGN})
      add_test(NAME ${name}_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
        -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include ${source})
      set_tests_properties(${name}_${n} PROPERTIES TIMEOUT 60 LABELS
        "build-nothing;compiler-contract:${source}")
      if(NOT n EQUAL 0)
        set_tests_properties(${name}_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
      endif()
      math(EXPR n "${n} + 1")
    endforeach()
  endfunction()
  core_refuses(core_bytes_refused "the bytes are not as many as the number has"
    "wire_integer" "the bytes are not as many as the number has")
  core_refuses(core_failure_refused "N is not the number of codes"
    "could not convert|excess elements" "this kind has no usual code"
    "this kind has no usual code" "give the enum 16 bits at most"
    "is_listed.*error::dry" "is_listed.*error::wet")
  core_refuses(core_panic_refused "vtr::panic|non-constexpr function 'panic'"
    "vtr::panic|non-constexpr function 'panic'")
  foreach(environment IN ITEMS hosted freestanding)
    set(source ${CMAKE_CURRENT_SOURCE_DIR}/tests/core_output_refused.cpp)
    add_test(NAME core_output_${environment} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -f${environment} -I${CMAKE_CURRENT_SOURCE_DIR}/include ${source})
    set_tests_properties(core_output_${environment} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${source}")
  endforeach()
  set_tests_properties(core_output_freestanding PROPERTIES PASS_REGULAR_EXPRESSION
    "end_of_output.* is not a member of|no member named 'end_of_output'")
endif()
vtr_benchmark(NAME core_bench SOURCES benchmarks/core_bench.cpp DEPS core)
vtr_example(NAME core_example SOURCES examples/core_example.cpp DEPS core
  OUTPUT examples/core_example.out DRIVER examples/core_example.py FOOTPRINT core)
vtr_example(NAME core_codes SOURCES examples/core_codes.cpp examples/png_size.hpp DEPS core
  OUTPUT examples/core_codes.out)
vtr_example(NAME core_sessions SOURCES examples/core_sessions.cpp DEPS core
  OUTPUT examples/core_sessions.out)
vtr_example(NAME core_two_lists SOURCES examples/core_two_lists.cpp DEPS core
  OUTPUT examples/core_two_lists.out)
vtr_example(NAME core_dma SOURCES examples/core_dma.cpp DEPS core
  OUTPUT examples/core_dma.out)
vtr_example(NAME core_png_test SOURCES examples/core_png_test.cpp DEPS core
  OUTPUT examples/core_png_test.out)
if(VTR_BUILD_TESTS AND NOT WIN32)
  # Strict pay-for-use (decision 0105): each vtr::raise instantiation is no larger than a
  # copy of its throw (tests/core_raise_probe.cpp), compiled with the preset's own flags,
  # so a program that does not trace throws pays nothing in raise. Not on Windows, whose
  # object files give no symbol's size.
  add_library(core_raise_probe OBJECT tests/core_raise_probe.cpp)
  target_link_libraries(core_raise_probe PRIVATE vtr_core vtr_warnings vtr_profile)
  add_test(NAME core_raise_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_OBJECTS:core_raise_probe>
    --no-larger "vtr::raise<vtr::state_conflict>\\(vtr::errc\\)"
                "bare_raise<vtr::state_conflict>\\(vtr::errc\\)"
    --no-larger "vtr::raise<vtr::io_failure, [^>]*probe_error>\\("
                "bare_raise<vtr::io_failure, [^>]*probe_error>\\("
    --no-larger "vtr::raise<vtr::io_failure, [^>]*listed_code>\\("
                "bare_raise<vtr::io_failure, [^>]*listed_code>\\(")
  set_tests_properties(core_raise_footprint PROPERTIES
    LABELS "footprint;build-target:core_raise_probe" TIMEOUT 60)
endif()
