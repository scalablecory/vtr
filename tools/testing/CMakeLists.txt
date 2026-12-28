cmake_minimum_required(VERSION 3.28)
project(vtr-testing VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

if(WIN32)
  set(child src/child_windows.cpp)
else()
  set(child src/child_posix.cpp src/model_switch.cpp)
endif()
vtr_library(NAME testing KIND tool SOURCES src/testing.cpp
  src/reserved_addresses.cpp ${child})
add_library(vtr_testing_main STATIC src/main.cpp)
target_link_libraries(vtr_testing_main PUBLIC vtr_testing)
target_link_libraries(vtr_testing_main PRIVATE vtr_warnings vtr_profile)
add_library(vtr_fuzz_replay STATIC src/fuzz_replay.cpp)
if(VTR_BUILD_TESTS)
  vtr_test(NAME testing_own_stack_test SOURCES tests/own_stack_test.cpp DEPS core)
  vtr_test(NAME testing_error_texts_test SOURCES tests/error_texts_test.cpp)
  if(NOT WIN32)
    # The emulator's line on an emulated child's abort (child_posix.cpp) is QEMU user mode's.
    vtr_test(NAME testing_child_test SOURCES tests/child_test.cpp)
  endif()
endif()
if(WIN32 AND VTR_BUILD_TESTS)
  vtr_test(NAME testing_child_steps_test SOURCES tests/child_steps_windows.cpp DEPS core
    ARGS "steps repeated")
  # A case whose child takes other steps must end the program and say so; a program that went
  # on would report its cases instead.
  foreach(steps IN ITEMS "another call" "another order" "no call" "an early panic"
      "an early crash" "an inner call")
    string(REPLACE " " "_" name "testing_child_steps_${steps}")
    add_test(NAME ${name} COMMAND testing_child_steps_test ${steps})
    set_tests_properties(${name} PROPERTIES TIMEOUT 60
      PASS_REGULAR_EXPRESSION "panics.hpp.*this test program ends here"
      FAIL_REGULAR_EXPRESSION "test\\(s\\)" LABELS "build-target:testing_child_steps_test")
  endforeach()
  set_tests_properties(testing_child_steps_an_inner_call PROPERTIES
    PASS_REGULAR_EXPRESSION "made a child call of its own.*this test program ends here")
  # A test program that an exception ends says which it was.
  function(names_exception name filter says)
    add_test(NAME ${name} COMMAND testing_child_steps_test ${filter})
    set_tests_properties(${name} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "${says}"
      FAIL_REGULAR_EXPRESSION "test\\(s\\)" LABELS "build-target:testing_child_steps_test")
  endfunction()
  names_exception(testing_thrown "thrown:" "exception: class std::runtime_error: nobody's")
  names_exception(testing_thrown_elsewhere "thrown elsewhere:" "not a std::exception")
  # The compiler plugin the toolchain file builds and loads (decision 0210 item 9).
  add_test(NAME catch_on_stack_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/catch_on_stack_windows.py ${CMAKE_CXX_COMPILER}
    "${CMAKE_CXX_FLAGS}" ${CMAKE_CURRENT_BINARY_DIR}/catch_on_stack)
  set_tests_properties(catch_on_stack_test PROPERTIES TIMEOUT 120 LABELS "build-nothing")
endif()
