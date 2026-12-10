# A multicore composition on io_uring (phase 7, decision 0029): one pinned executor per
# core, SO_REUSEPORT listeners, cross-core messages through rings with doorbells. The run
# test is the self test (4 cores, 400 requests from this process).
vtr_example(NAME multicore_http SOURCES main.cpp
  DEPS http uring executor sync topology-linux RUN ARGS --self-test)
# The simulated twin (C-I1, C-I2): the per-core protocol (multicore_app.hpp) with one
# executor per core, driven in one thread with the simulator over the native stack.
vtr_test(NAME multicore_http_sim SOURCES sim.cpp LABELS "sim"
  DEPS http netstack simulation executor pools random sync)
if(TARGET multicore_http_sim)
  target_include_directories(multicore_http_sim PRIVATE ${VTR_ROOT}/libraries/net/netstack/tests)
endif()
# The control for the M1 gates' forbids (web-app): a multicore composition links them.
if(TARGET multicore_http AND VTR_BUILD_TESTS)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME multicore_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:multicore_http>
    --require "uring::doorbell" --require "pin_this_thread")
  set_tests_properties(multicore_footprint PROPERTIES LABELS footprint TIMEOUT 60)
endif()
