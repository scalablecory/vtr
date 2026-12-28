# The measuring kit as programs, so that a change to a library it uses cannot break it in silence
# (README.md). Added by examples/contour-wav on Linux and by tests/windows, not by the root file,
# whose every change makes the outer tier test the whole tree.
#
# What this does not do: the outer tier counts research/ as documents and tests no library's
# users, so neither a change to the kit nor one to signal-resample or contour runs it there. The
# last line does, and `tools/check.py test measuring_kit_test`.
set(kit_deps wav contour filter-design signal-resample)
if(WIN32)
  # NOTHING STARTS THIS PROGRAM: it plays through the computer's sound card. So it has no RUN and
  # no test. It is compiled and linked when the whole preset is built, or its target.
  vtr_example(NAME measuring_kit_measure SOURCES measure.cpp DEPS ${kit_deps})
  return()
endif()

vtr_example(NAME measuring_kit SOURCES kit.cpp DEPS ${kit_deps})
vtr_example(NAME measuring_kit_simulate SOURCES tests/simulate.cpp DEPS ${kit_deps} audio)
if(TARGET measuring_kit AND VTR_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
  foreach(program IN ITEMS measuring_kit measuring_kit_simulate)
    target_compile_options(${program} PRIVATE -O2) # they compute for minutes without it
  endforeach()
  # One device of the many that tests/run.py tries. It reads and writes files alone.
  add_test(NAME measuring_kit_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/once.py
    $<TARGET_FILE:measuring_kit> $<TARGET_FILE:measuring_kit_simulate>)
  set_tests_properties(measuring_kit_test PROPERTIES TIMEOUT 120
    LABELS "build-target:measuring_kit;build-target:measuring_kit_simulate")
endif()
