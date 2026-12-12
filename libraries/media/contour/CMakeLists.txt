cmake_minimum_required(VERSION 3.28)
project(vtr-contour VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME contour KIND portable HEADER_ONLY DEPS audio-process filter-design audio-dynamics)
vtr_test(NAME contour_test SOURCES tests/test.cpp DEPS contour)
vtr_test(NAME contour_dynamics_test SOURCES tests/dynamics.cpp DEPS contour)
vtr_benchmark(NAME contour_bench SOURCES benchmarks/bench.cpp DEPS contour)
vtr_example(NAME contour_example SOURCES examples/example.cpp DEPS contour RUN FOOTPRINT contour)
vtr_example(NAME contour_chain_example SOURCES examples/chain.cpp DEPS contour RUN)
if(TARGET contour_example AND VTR_BUILD_TESTS)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME contour_static_no_dynamics COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:contour_example>
    --forbid "vtr::(audio_dynamics|signal_envelope|gain_curve)::")
  set_tests_properties(contour_static_no_dynamics PROPERTIES TIMEOUT 60
    LABELS "footprint;build-target:contour_example")
endif()
