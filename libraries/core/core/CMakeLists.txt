cmake_minimum_required(VERSION 3.28)
project(vtr-core VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME core KIND portable HEADER_ONLY)
vtr_test(NAME core_test SOURCES tests/core_test.cpp DEPS core)
vtr_test(NAME core_failure_test SOURCES tests/core_failure_test.cpp DEPS core)
vtr_benchmark(NAME core_bench SOURCES benchmarks/core_bench.cpp DEPS core)
vtr_example(NAME core_example SOURCES examples/core_example.cpp DEPS core
  OUTPUT examples/core_example.out FOOTPRINT core)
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
                "bare_raise<vtr::io_failure, [^>]*probe_error>\\(")
  set_tests_properties(core_raise_footprint PROPERTIES
    LABELS "footprint;build-target:core_raise_probe" TIMEOUT 60)
endif()
