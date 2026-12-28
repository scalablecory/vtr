cmake_minimum_required(VERSION 3.28)
project(vtr-canvas VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME canvas KIND portable DEPS core fmath log qr text-grid
  SOURCES src/present.cpp src/zoned_sink.cpp src/zoned_draw.cpp)
vtr_test(NAME canvas_test SOURCES tests/canvas_test.cpp tests/canvas_shapes_test.cpp DEPS canvas)
vtr_test(NAME canvas_zoned_test SOURCES tests/canvas_zoned_test.cpp DEPS canvas executor)
vtr_test(NAME canvas_scan_test SOURCES tests/canvas_scan_test.cpp DEPS canvas qr executor)
vtr_test(NAME canvas_lanes_test SOURCES tests/canvas_lanes_test.cpp DEPS canvas)
vtr_test(NAME canvas_chain_test SOURCES tests/canvas_chain_test.cpp DEPS canvas)
vtr_test(NAME canvas_visitor_test SOURCES tests/canvas_visitor_test.cpp DEPS canvas)
vtr_test(NAME canvas_wait_test SOURCES tests/canvas_wait_test.cpp DEPS canvas)
vtr_fuzz(NAME canvas_zoned_fuzz SOURCES fuzz/zoned_fuzz.cpp DEPS canvas
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME canvas_bench SOURCES benchmarks/canvas_bench.cpp DEPS canvas)
vtr_example(NAME zoned_display SOURCES examples/zoned_display.cpp DEPS canvas
  OUTPUT examples/zoned_display.out FOOTPRINT canvas)
# The example's screen read back by the zone reader the QEMU tests use
# (tools/test-runner/screen_text.py): what tests/zoned_screen.txt holds.
if(VTR_BUILD_TESTS AND VTR_BUILD_EXAMPLES AND TARGET zoned_display)
  add_test(NAME canvas_zoned_screen COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/zoned_screen_test.py $<TARGET_FILE:zoned_display>)
  set_tests_properties(canvas_zoned_screen PROPERTIES
    LABELS "build-target:zoned_display" TIMEOUT 60)
endif()
