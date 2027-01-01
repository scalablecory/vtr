cmake_minimum_required(VERSION 3.28)
project(vtr-executor VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME executor KIND portable HEADER_ONLY DEPS core coro time async-io)
vtr_test(NAME executor_test SOURCES tests/executor_test.cpp DEPS executor simulation)
vtr_test(NAME executor_idle_test SOURCES tests/executor_idle_test.cpp DEPS executor)
vtr_test(NAME executor_exception_test SOURCES tests/executor_exception_test.cpp
  DEPS executor simulation)
vtr_test(NAME executor_run_test SOURCES tests/executor_run_test.cpp DEPS executor simulation)
vtr_test(NAME executor_launch_test SOURCES tests/executor_launch_test.cpp DEPS executor simulation)
vtr_test(NAME executor_program_test SOURCES tests/executor_program_test.cpp DEPS executor)
vtr_test(NAME executor_program_model_test SOURCES tests/executor_program_model_test.cpp
  DEPS executor)
if(TARGET executor_program_model_test)
  target_compile_options(executor_program_model_test PRIVATE -O2) # the model's many schedules
  if(CMAKE_CXX_FLAGS MATCHES "-fsanitize")
    target_compile_definitions(executor_program_model_test PRIVATE VTR_PREEMPTIONS=2)
  endif()
endif()
vtr_test(NAME executor_quiet_timer_test SOURCES tests/executor_quiet_timer_test.cpp
  DEPS executor simulation)
vtr_test(NAME executor_race_test SOURCES tests/executor_race_test.cpp DEPS executor simulation)
vtr_test(NAME executor_callback_test SOURCES tests/executor_callback_test.cpp
  DEPS executor simulation)
vtr_test(NAME executor_with_scope_test SOURCES tests/executor_with_scope_test.cpp
  DEPS executor simulation)
vtr_test(NAME executor_core_use_test SOURCES tests/executor_core_use_test.cpp DEPS executor)
if(TARGET executor_test)
  find_package(Threads REQUIRED)
  target_link_libraries(executor_test PRIVATE Threads::Threads)
  target_link_libraries(executor_core_use_test PRIVATE Threads::Threads)
endif()
# The ownership checks that cost a climb of the heap (VTR_DEBUG_ASSERT), in a binary of
# their own so no program compiles the inline heap code both ways.
vtr_test(NAME timer_owner_test SOURCES tests/timer_owner_test.cpp DEPS executor simulation)
if(TARGET timer_owner_test)
  target_compile_definitions(timer_owner_test PRIVATE VTR_DEBUG_CHECKS)
endif()
vtr_test(NAME executor_interrupt_gate_test SOURCES tests/executor_interrupt_gate_test.cpp
  DEPS executor simulation)
vtr_test(NAME executor_on_line_test SOURCES tests/executor_on_line_test.cpp
  DEPS executor simulation)
# The count of waits that serve nothing (VTR_DEBUG_CHECKS), which changes the source's size.
vtr_test(NAME executor_interrupt_spin_test SOURCES tests/executor_interrupt_spin_test.cpp
  DEPS executor simulation)
if(TARGET executor_interrupt_spin_test)
  target_compile_definitions(executor_interrupt_spin_test PRIVATE VTR_DEBUG_CHECKS)
endif()
vtr_test(NAME executor_refused_test SOURCES tests/executor_refused_test.cpp
  DEPS executor simulation allocators REFUSES_NTH)
vtr_benchmark(NAME executor_bench SOURCES benchmarks/executor_bench.cpp DEPS executor simulation)
vtr_example(NAME executor_launch SOURCES examples/executor_launch.cpp
  DEPS executor OUTPUT examples/executor_launch.out FOOTPRINT executor)
vtr_example(NAME executor_stall SOURCES examples/executor_stall.cpp
  DEPS executor OUTPUT examples/executor_stall.out)
# Real sockets: the executor knows neither the ring nor the port, this program picks one.
if(WIN32)
  set(executor_net iocp)
else()
  set(executor_net uring)
endif()
vtr_example(NAME executor_shop SOURCES examples/executor_shop.cpp
  DEPS executor pools ${executor_net} OUTPUT examples/executor_shop.out)
# These run on the simulator's clock, so that their times are the same in each run.
vtr_example(NAME executor_limit SOURCES examples/executor_limit.cpp examples/valve.hpp
  DEPS executor simulation OUTPUT examples/executor_limit.out)
vtr_example(NAME executor_gauge SOURCES examples/executor_gauge.cpp DEPS executor simulation
  OUTPUT examples/executor_gauge.out)
vtr_example(NAME executor_valve_test SOURCES examples/executor_valve_test.cpp examples/valve.hpp
  DEPS executor simulation OUTPUT examples/executor_valve_test.out)
vtr_example(NAME executor_beacon SOURCES examples/executor_beacon.cpp DEPS executor simulation
  OUTPUT examples/executor_beacon.out)
vtr_example(NAME executor_engines SOURCES examples/executor_engines.cpp DEPS executor simulation
  OUTPUT examples/executor_engines.out)
# The guide shows the bytes and allocations of two builds; the others only run it.
set(executor_cost_output RUN)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING AND NOT CMAKE_CXX_FLAGS)
  if(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(executor_cost_output OUTPUT examples/executor_cost.gcc.out)
  elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
         CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
    set(executor_cost_output OUTPUT examples/executor_cost.clang.out)
  endif()
endif()
vtr_example(NAME executor_cost SOURCES examples/executor_cost.cpp DEPS executor simulation
  ${executor_cost_output})
