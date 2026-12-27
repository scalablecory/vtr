cmake_minimum_required(VERSION 3.28)
project(vtr-audio VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME audio KIND portable HEADER_ONLY
  DEPS core fmath audio-dynamics audio-meter audio-sample filter-design signal-envelope
    signal-filter signal-resample)
vtr_test(NAME audio_effects_test SOURCES tests/audio_effects_test.cpp DEPS audio filter-design)
# It replaces operator new, which ThreadSanitizer's runtime defines too: it does not link there.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
  vtr_test(NAME audio_chain_test SOURCES tests/audio_chain_test.cpp DEPS audio audio-sample)
endif()
vtr_test(NAME audio_change_test SOURCES tests/audio_change_test.cpp DEPS audio)
vtr_test(NAME audio_loudness_test SOURCES tests/audio_loudness_test.cpp DEPS audio audio-sample)
vtr_test(NAME audio_band_test SOURCES tests/audio_band_test.cpp DEPS audio audio-sample)
vtr_test(NAME audio_duck_test SOURCES tests/audio_duck_test.cpp DEPS audio)
vtr_test(NAME audio_player_test SOURCES tests/audio_player_test.cpp DEPS audio audio-sample)
vtr_test(NAME audio_player_rate_test SOURCES tests/audio_player_rate_test.cpp DEPS audio audio-sample)
vtr_test(NAME audio_rate_test SOURCES tests/audio_rate_test.cpp DEPS audio audio-sample)
vtr_test(NAME audio_limiter_test SOURCES tests/audio_limiter_test.cpp DEPS audio audio-sample)
vtr_test(NAME audio_room_test SOURCES tests/audio_room_test.cpp DEPS audio audio-sample)
# What must not compile, and what the compiler says (tests/audio_refused.cpp). The include
# directories are those of a test of this library, in a response file.
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  set(audio_refused_flags ${CMAKE_CURRENT_BINARY_DIR}/audio_refused_flags.rsp)
  file(GENERATE OUTPUT ${audio_refused_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:audio_rate_test,INCLUDE_DIRECTORIES>,\n-I>\n")
  set(audio_refused_expect "compiles" "give it that sound too"
    "no effect of this chain listens to another sound" "give it two blocks"
    "cannot be mixed with the one that came" "a chain keeps its rate" "only one to_rate in a chain"
    "needs a chain without to_rate" "the sound needs a std::vector" "put a limiter{} behind it"
    "put a limiter{} behind it" "put a limiter{} behind it" "put a limiter{} behind it"
    "give it a function `audio::decibels room" "gives_way makes the effect weaker"
    "stands beside with_room")
  foreach(n RANGE 15)
    add_test(NAME audio_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${audio_refused_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/audio_refused.cpp)
    set_tests_properties(audio_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/audio_refused.cpp")
    list(GET audio_refused_expect ${n} expect)
    if(n GREATER 0)
      set_tests_properties(audio_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
endif()
vtr_benchmark(NAME audio_bench SOURCES benchmarks/audio_bench.cpp DEPS audio)
vtr_fuzz(NAME audio_chain_fuzz SOURCES fuzz/audio_chain_fuzz.cpp DEPS audio
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME audio_player_fuzz SOURCES fuzz/audio_player_fuzz.cpp DEPS audio audio-sample
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/audio_player_fuzz_corpus)
vtr_fuzz(NAME audio_rate_fuzz SOURCES fuzz/audio_rate_fuzz.cpp DEPS audio
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/audio_rate_fuzz_corpus)
vtr_fuzz(NAME audio_room_fuzz SOURCES fuzz/audio_room_fuzz.cpp DEPS audio
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/audio_room_fuzz_corpus)
vtr_example(NAME audio_voice SOURCES examples/audio_voice.cpp DEPS audio wav
  OUTPUT examples/audio_voice.out DRIVER examples/audio_files.py)
vtr_example(NAME audio_concert SOURCES examples/audio_concert.cpp DEPS audio wav
  OUTPUT examples/audio_concert.out DRIVER examples/audio_files.py)
vtr_example(NAME audio_fade SOURCES examples/audio_fade.cpp DEPS audio wav
  OUTPUT examples/audio_fade.out DRIVER examples/audio_garden.py)
vtr_example(NAME audio_master SOURCES examples/audio_master.cpp DEPS audio audio-sample
  OUTPUT examples/audio_master.out)
vtr_example(NAME audio_evening SOURCES examples/audio_evening.cpp DEPS audio audio-sample
  OUTPUT examples/audio_evening.out)
vtr_example(NAME audio_call SOURCES examples/audio_call.cpp DEPS audio
  OUTPUT examples/audio_call.out)
vtr_example(NAME audio_doorbell SOURCES examples/audio_doorbell.cpp DEPS audio
  OUTPUT examples/audio_doorbell.out)
# A player that takes only its own rate links nothing of the change of the rate, whose table is
# 60 KB; and the default one does, or this gate would look for a name that nobody has.
if(TARGET audio_doorbell AND NOT WIN32)
  add_test(NAME audio_same_rate_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:audio_doorbell>
    --forbid resampler_filter_table --forbid "vtr::signal_resample::")
  set_tests_properties(audio_same_rate_footprint PROPERTIES TIMEOUT 60
    LABELS "footprint;build-target:audio_doorbell")
  if(TARGET audio_fade)
    add_test(NAME audio_any_rate_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:audio_fade>
      --require resampler_filter_table)
    set_tests_properties(audio_any_rate_footprint PROPERTIES TIMEOUT 60
      LABELS "footprint;build-target:audio_fade")
  endif()
endif()
vtr_example(NAME audio_telephone SOURCES examples/audio_telephone.cpp DEPS audio
  OUTPUT examples/audio_telephone.out FOOTPRINT audio)
vtr_example(NAME audio_presets SOURCES examples/audio_presets.cpp DEPS audio
  OUTPUT examples/audio_presets.out)
vtr_example(NAME audio_tremolo SOURCES examples/audio_tremolo.cpp DEPS audio
  OUTPUT examples/audio_tremolo.out)
vtr_example(NAME audio_picture SOURCES examples/audio_picture.cpp DEPS audio
  OUTPUT examples/audio_picture.svg)
