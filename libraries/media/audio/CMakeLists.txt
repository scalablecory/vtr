cmake_minimum_required(VERSION 3.28)
project(vtr-audio VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME audio KIND portable HEADER_ONLY
  DEPS core fmath audio-dynamics audio-meter audio-sample filter-design signal-filter)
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
vtr_benchmark(NAME audio_bench SOURCES benchmarks/audio_bench.cpp DEPS audio)
vtr_fuzz(NAME audio_chain_fuzz SOURCES fuzz/audio_chain_fuzz.cpp DEPS audio
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME audio_player_fuzz SOURCES fuzz/audio_player_fuzz.cpp DEPS audio audio-sample
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/audio_player_fuzz_corpus)
vtr_example(NAME audio_voice SOURCES examples/audio_voice.cpp DEPS audio wav
  OUTPUT examples/audio_voice.out DRIVER examples/audio_files.py)
vtr_example(NAME audio_concert SOURCES examples/audio_concert.cpp DEPS audio wav
  OUTPUT examples/audio_concert.out DRIVER examples/audio_files.py)
vtr_example(NAME audio_fade SOURCES examples/audio_fade.cpp DEPS audio wav
  OUTPUT examples/audio_fade.out DRIVER examples/audio_garden.py)
vtr_example(NAME audio_telephone SOURCES examples/audio_telephone.cpp DEPS audio
  OUTPUT examples/audio_telephone.out FOOTPRINT audio)
vtr_example(NAME audio_presets SOURCES examples/audio_presets.cpp DEPS audio
  OUTPUT examples/audio_presets.out)
vtr_example(NAME audio_tremolo SOURCES examples/audio_tremolo.cpp DEPS audio
  OUTPUT examples/audio_tremolo.out)
vtr_example(NAME audio_picture SOURCES examples/audio_picture.cpp DEPS audio
  OUTPUT examples/audio_picture.svg)
