cmake_minimum_required(VERSION 3.28)
project(vtr-contour VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME contour KIND portable HEADER_ONLY DEPS audio-process filter-design audio-dynamics)
vtr_test(NAME contour_test SOURCES tests/test.cpp DEPS contour)
vtr_test(NAME contour_dynamics_test SOURCES tests/dynamics.cpp DEPS contour)
vtr_benchmark(NAME contour_bench SOURCES benchmarks/bench.cpp DEPS contour)
vtr_example(NAME contour_first SOURCES examples/contour_first.cpp
  DEPS contour audio-sample wav OUTPUT examples/contour_first.out)
vtr_example(NAME contour_picture SOURCES examples/contour_picture.cpp DEPS contour
  OUTPUT examples/contour_picture.svg)
vtr_example(NAME contour_knobs SOURCES examples/contour_knobs.cpp DEPS contour
  OUTPUT examples/contour_knobs.out FOOTPRINT contour)
vtr_example(NAME contour_hold SOURCES examples/contour_hold.cpp DEPS contour
  OUTPUT examples/contour_hold.out)
vtr_example(NAME contour_two SOURCES examples/contour_two.cpp DEPS contour
  OUTPUT examples/contour_two.out)
vtr_example(NAME contour_refused SOURCES examples/contour_refused.cpp DEPS contour
  OUTPUT examples/contour_refused.out)
if(TARGET contour_first AND VTR_BUILD_TESTS)
  add_test(NAME contour_static_no_dynamics COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:contour_first>
    --forbid "vtr::(audio_dynamics|signal_envelope|gain_curve)::")
  set_tests_properties(contour_static_no_dynamics PROPERTIES TIMEOUT 60
    LABELS "footprint;build-target:contour_first")
endif()
