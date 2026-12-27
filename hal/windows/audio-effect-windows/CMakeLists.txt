cmake_minimum_required(VERSION 3.28)
project(vtr-audio-effect-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME audio-effect-windows KIND hosted DEPS core audio audio-effect
  SOURCES src/audio_service.cpp src/driver_package.cpp src/effect_keys.cpp src/effect_object.cpp src/exports.cpp
    src/install_steps.cpp src/installation.cpp src/locked_pages.cpp src/output.cpp
    src/settings.cpp src/store.cpp src/testing_engine.cpp src/testing_engine_here.cpp
    src/testing_watch.cpp src/this_computer_drivers.cpp src/this_computer_files.cpp
    src/this_computer_signing.cpp src/this_computer_sound.cpp)
# The second line is for `installation` alone: a program without it imports none of them.
target_link_libraries(vtr_audio_effect_windows PUBLIC ole32 advapi32 cfgmgr32
  crypt32 ncrypt newdev setupapi shell32)
include(${CMAKE_CURRENT_LIST_DIR}/audio_effect.cmake)

vtr_test(NAME audio_effect_object_test SOURCES tests/audio_effect_windows_object_test.cpp
  DEPS audio-effect-windows)
vtr_test(NAME audio_effect_room_test SOURCES tests/audio_effect_windows_room_test.cpp
  DEPS audio-effect-windows)
vtr_test(NAME audio_effect_install_test SOURCES tests/audio_effect_windows_install_test.cpp
  DEPS audio-effect-windows)
if(VTR_BUILD_EXAMPLES OR VTR_BUILD_TESTS)
  # Beside the programs that load it.
  vtr_audio_effect(NAME night SOURCES examples/night.cpp VERSION 1.0)
endif()
if(VTR_BUILD_TESTS)
  # The same with what must not be in it, which the test's engine refuses.
  vtr_audio_effect(NAME night_with_manifest SOURCES examples/night.cpp VERSION 1.0)
  target_link_libraries(night_with_manifest PRIVATE -Wl,/MANIFEST:EMBED)
endif()
vtr_test(NAME audio_effect_settings_test SOURCES tests/audio_effect_windows_settings_test.cpp
  DEPS audio-effect-windows)
vtr_test(NAME audio_effect_output_test SOURCES tests/audio_effect_windows_output_test.cpp
  DEPS audio-effect-windows)
# They try the DLL, whose two files are named here for the guide: this output is their test.
vtr_example(NAME audio_effect_night_try
  SOURCES examples/night_try.cpp examples/night.cpp examples/night.hpp examples/loud_scene.hpp
  DEPS audio-effect-windows OUTPUT examples/night_try.out)
vtr_example(NAME audio_effect_night_knobs SOURCES examples/night_knobs.cpp
  DEPS audio-effect-windows OUTPUT examples/night_knobs.out)
# Compiled and never run by a test: it changes the computer.
vtr_example(NAME audio_effect_night_install
  SOURCES tests/audio_effect_windows_night_install.cpp DEPS audio-effect-windows)
vtr_carries_effect(audio_effect_night_install night
  tests/audio_effect_windows_night_install.cpp)
foreach(user IN ITEMS audio_effect_settings_test audio_effect_night_try
    audio_effect_night_knobs)
  if(TARGET ${user})
    add_dependencies(${user} night)
  endif()
endforeach()
if(TARGET audio_effect_settings_test)
  add_dependencies(audio_effect_settings_test night_with_manifest)
endif()
vtr_benchmark(NAME audio_effect_windows_bench SOURCES benchmarks/audio_effect_windows_bench.cpp
  DEPS audio-effect-windows)
# Both must end with the watch's status, and its words.
vtr_example(NAME audio_effect_rude_log SOURCES tests/audio_effect_windows_rude_log.cpp
  DEPS audio-effect-windows OUTPUT tests/audio_effect_windows_rude_log.out STATUS 3)
vtr_example(NAME audio_effect_rude SOURCES tests/audio_effect_windows_rude.cpp
  DEPS audio-effect-windows OUTPUT tests/audio_effect_windows_rude.out STATUS 3)
