cmake_minimum_required(VERSION 3.28)
project(vtr-contour VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME contour KIND portable HEADER_ONLY
  DEPS fmath audio audio-process audio-dynamics filter-design signal-envelope signal-filter)
vtr_test(NAME contour_test SOURCES tests/test.cpp DEPS contour)
vtr_test(NAME contour_dynamics_test SOURCES tests/dynamics.cpp DEPS contour)
vtr_test(NAME contour_enhancer_test SOURCES tests/contour_enhancer_test.cpp
  DEPS contour audio-sample)
vtr_test(NAME contour_moving_test SOURCES tests/contour_moving_test.cpp
  DEPS contour audio-sample)
vtr_fuzz(NAME contour_enhancer_fuzz SOURCES fuzz/contour_enhancer_fuzz.cpp DEPS contour
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME contour_moving_fuzz SOURCES fuzz/contour_moving_fuzz.cpp DEPS contour
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/contour_moving_fuzz_corpus)
vtr_benchmark(NAME contour_bench SOURCES benchmarks/bench.cpp DEPS contour)
vtr_example(NAME contour_first SOURCES examples/contour_first.cpp DEPS contour wav
  OUTPUT examples/contour_first.out DRIVER examples/contour_band.py)
vtr_example(NAME contour_listen SOURCES examples/contour_listen.cpp DEPS contour wav
  OUTPUT examples/contour_listen.out DRIVER examples/contour_song.py)
vtr_example(NAME contour_picture SOURCES examples/contour_picture.cpp DEPS contour
  OUTPUT examples/contour_picture.svg)
vtr_example(NAME contour_knobs SOURCES examples/contour_knobs.cpp DEPS contour
  OUTPUT examples/contour_knobs.out)
vtr_example(NAME contour_movement SOURCES examples/contour_movement.cpp DEPS contour
  OUTPUT examples/contour_movement.out)
vtr_example(NAME contour_two SOURCES examples/contour_two.cpp DEPS contour
  OUTPUT examples/contour_two.out)
vtr_example(NAME contour_parts SOURCES examples/contour_parts.cpp DEPS contour
  OUTPUT examples/contour_parts.out FOOTPRINT contour)
vtr_example(NAME contour_refused SOURCES examples/contour_refused.cpp
  DEPS contour audio-sample
  OUTPUT examples/contour_refused.out)
if(TARGET contour_parts AND VTR_BUILD_TESTS)
  add_test(NAME contour_static_no_dynamics COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:contour_parts>
    --forbid "vtr::(audio_dynamics|signal_envelope|gain_curve)::")
  set_tests_properties(contour_static_no_dynamics PROPERTIES TIMEOUT 60
    LABELS "footprint;build-target:contour_parts")
endif()
