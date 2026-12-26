cmake_minimum_required(VERSION 3.28)
project(vtr-audio-effect VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME audio-effect KIND portable HEADER_ONLY DEPS core audio)
vtr_test(NAME audio_effect_knobs_test SOURCES tests/audio_effect_knobs_test.cpp
  DEPS audio-effect)
vtr_test(NAME audio_effect_running_test SOURCES tests/audio_effect_running_test.cpp
  DEPS audio-effect)
vtr_test(NAME audio_effect_threads_test SOURCES tests/audio_effect_threads_test.cpp
  DEPS audio-effect)
vtr_test(NAME audio_effect_wave_format_test SOURCES tests/audio_effect_wave_format_test.cpp
  DEPS audio-effect)
# What must not compile, and what the compiler says (tests/audio_effect_refused.cpp).
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  set(audio_effect_refused_flags ${CMAKE_CURRENT_BINARY_DIR}/audio_effect_refused_flags.rsp)
  file(GENERATE OUTPUT ${audio_effect_refused_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:audio_effect_running_test,INCLUDE_DIRECTORIES>,\n-I>\n")
  set(audio_effect_refused_expect "compiles" "such as uuidgen prints"
    "must be a description" "starts between them" "a name of its own" "as std::tuple"
    "must be noexcept" "a chain keeps its rate" "gentel")
  foreach(n RANGE 8)
    add_test(NAME audio_effect_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${audio_effect_refused_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/audio_effect_refused.cpp)
    set_tests_properties(audio_effect_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/audio_effect_refused.cpp")
    list(GET audio_effect_refused_expect ${n} expect)
    if(n GREATER 0)
      set_tests_properties(audio_effect_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
endif()
vtr_fuzz(NAME audio_effect_fuzz SOURCES fuzz/audio_effect_fuzz.cpp DEPS audio-effect
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/audio_effect_fuzz_corpus)
vtr_benchmark(NAME audio_effect_bench SOURCES benchmarks/audio_effect_bench.cpp
  DEPS audio-effect)
vtr_example(NAME audio_effect_first SOURCES examples/audio_effect_first.cpp DEPS audio-effect wav
  OUTPUT examples/audio_effect_first.out DRIVER examples/audio_effect_first.py)
vtr_example(NAME audio_effect_turn SOURCES examples/audio_effect_turn.cpp DEPS audio-effect
  OUTPUT examples/audio_effect_turn.out FOOTPRINT audio-effect)
vtr_example(NAME audio_effect_by_name SOURCES examples/audio_effect_by_name.cpp
  DEPS audio-effect OUTPUT examples/audio_effect_by_name.out)
