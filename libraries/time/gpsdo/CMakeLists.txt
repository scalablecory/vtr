cmake_minimum_required(VERSION 3.28)
project(vtr-gpsdo VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME gpsdo KIND portable HEADER_ONLY
            DEPS core fmath linalg timebase robust estimation servo stability)
vtr_test(NAME gpsdo_test SOURCES tests/gpsdo_test.cpp DEPS gpsdo clocksim)
if(TARGET gpsdo_test)
  # The twin runs days of one-second loop updates. The loop, the filters and the twin are
  # all header-only, so the test is optimized in every preset, debug included: 64 s at
  # -O0 on linux-gcc alone at load 9 (182 s in CI); at -O2 16 s, and 38 s on linux-asan,
  # at load 6 (2026-12-12).
  # -ffp-contract=off (vtr_profile) keeps the arithmetic as written at either level.
  target_compile_options(gpsdo_test PRIVATE -O2)
endif()
vtr_test(NAME gpsdo_capture_test SOURCES tests/capture_test.cpp DEPS gpsdo clocksim)
vtr_fuzz(NAME gpsdo_capture_fuzz SOURCES fuzz/capture_fuzz.cpp DEPS gpsdo
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_test(NAME gpsdo_ensemble_test SOURCES tests/clock_ensemble_test.cpp DEPS gpsdo clocksim)
vtr_test(NAME gpsdo_clock_test SOURCES tests/gpsdo_clock_test.cpp DEPS gpsdo clocksim)
vtr_test(NAME gpsdo_coverage_test SOURCES tests/gpsdo_coverage_test.cpp DEPS gpsdo clocksim)
vtr_test(NAME gpsdo_ensemble_clock_test SOURCES tests/gpsdo_ensemble_clock_test.cpp
  DEPS gpsdo clocksim)
vtr_test(NAME gpsdo_two_receivers_test SOURCES tests/gpsdo_two_receivers_test.cpp
  DEPS gpsdo clocksim)
# The same for the others that simulate days of seconds: the capture and ensemble twins
# took 90 s and 252 s at -O0 under the outer tier's load; 12 s and 16 s at -O2 alone at
# load 4 to 10 (2026-12-13).
foreach(t gpsdo_capture_test gpsdo_ensemble_test gpsdo_clock_test gpsdo_coverage_test
          gpsdo_ensemble_clock_test gpsdo_two_receivers_test)
  if(TARGET ${t})
    target_compile_options(${t} PRIVATE -O2)
  endif()
endforeach()
# Emulated they are fifteen times slower: gpsdo_ensemble_clock_test took 291 s on
# linux-aarch64. There they count over fewer days: the arithmetic is the same to the bit.
foreach(t gpsdo_coverage_test gpsdo_ensemble_clock_test gpsdo_two_receivers_test)
  if(TARGET ${t} AND CMAKE_CROSSCOMPILING_EMULATOR)
    target_compile_definitions(${t} PRIVATE VTR_FEWER_DAYS)
  endif()
endforeach()
vtr_benchmark(NAME gpsdo_bench SOURCES benchmarks/gpsdo_bench.cpp DEPS gpsdo)
vtr_example(NAME gpsdo_first SOURCES examples/gpsdo_first.cpp DEPS gpsdo clocksim nmea
  OUTPUT examples/gpsdo_first.out FOOTPRINT gpsdo)
vtr_example(NAME gpsdo_events SOURCES examples/gpsdo_events.cpp DEPS gpsdo clocksim nmea
  OUTPUT examples/gpsdo_events.out)
vtr_example(NAME gpsdo_three SOURCES examples/gpsdo_three.cpp DEPS gpsdo clocksim nmea
  OUTPUT examples/gpsdo_three.out)
vtr_example(NAME gpsdo_liar SOURCES examples/gpsdo_liar.cpp DEPS gpsdo clocksim
  OUTPUT examples/gpsdo_liar.svg)
vtr_example(NAME gpsdo_learn SOURCES examples/gpsdo_learn.cpp DEPS gpsdo clocksim
  OUTPUT examples/gpsdo_learn.out)
vtr_example(NAME gpsdo_dac SOURCES examples/gpsdo_dac.cpp DEPS gpsdo clocksim servo
  OUTPUT examples/gpsdo_dac.out)
vtr_example(NAME gpsdo_timer SOURCES examples/gpsdo_timer.cpp DEPS gpsdo clocksim
  OUTPUT examples/gpsdo_timer.out)
if(CMAKE_CROSSCOMPILING_EMULATOR) # only built: emulated, each runs for over a minute
  vtr_example(NAME gpsdo_trouble SOURCES examples/gpsdo_trouble.cpp DEPS gpsdo clocksim)
  vtr_example(NAME gpsdo_days SOURCES examples/gpsdo_days.cpp DEPS gpsdo clocksim)
else()
  vtr_example(NAME gpsdo_trouble SOURCES examples/gpsdo_trouble.cpp DEPS gpsdo clocksim
    OUTPUT examples/gpsdo_trouble.out)
  vtr_example(NAME gpsdo_days SOURCES examples/gpsdo_days.cpp DEPS gpsdo clocksim
    OUTPUT examples/gpsdo_days.out)
endif()
# They simulate days, and are optimized in every preset as the tests above: at -O0
# gpsdo_trouble alone takes 30 s (linux-gcc, AMD Ryzen 9 5950X).
foreach(t gpsdo_first gpsdo_events gpsdo_trouble gpsdo_days)
  if(TARGET ${t})
    target_compile_options(${t} PRIVATE -O2)
  endif()
endforeach()
