cmake_minimum_required(VERSION 3.28)
project(vtr-audio-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Without ALSA's headers (libasound2-dev) the tree still configures, for all who build something
# else; the component is known all the same, and only building it fails.
find_package(ALSA QUIET)
vtr_library(NAME audio-linux KIND hosted DEPS audio-output SOURCES src/output.cpp)
if(ALSA_FOUND)
  target_link_libraries(vtr_audio_linux PUBLIC ALSA::ALSA)
else()
  message(STATUS "audio-linux: no ALSA headers (libasound2-dev): it can't be built here")
endif()
vtr_test(NAME audio_linux_test SOURCES tests/audio_linux_test.cpp DEPS audio-linux)
if(VTR_BUILD_TESTS)
  set_tests_properties(audio_linux_test PROPERTIES
    ENVIRONMENT "ALSA_CONFIG_PATH=${CMAKE_CURRENT_SOURCE_DIR}/tests/alsa-null.conf")
endif()
vtr_benchmark(NAME audio_linux_bench SOURCES benchmarks/audio_linux_bench.cpp DEPS audio-linux)
if(VTR_BUILD_TESTS AND VTR_BUILD_BENCHMARKS)
  set_tests_properties(audio_linux_bench_smoke PROPERTIES
    ENVIRONMENT "ALSA_CONFIG_PATH=${CMAKE_CURRENT_SOURCE_DIR}/tests/alsa-null.conf")
endif()
vtr_example(NAME audio_linux_first SOURCES examples/audio_linux_first.cpp DEPS audio-linux
  OUTPUT examples/audio_linux_first.out)
if(VTR_BUILD_TESTS AND VTR_BUILD_EXAMPLES)
  set_tests_properties(audio_linux_first_runs PROPERTIES
    ENVIRONMENT "ALSA_CONFIG_PATH=${CMAKE_CURRENT_SOURCE_DIR}/tests/alsa-null.conf")
endif()
