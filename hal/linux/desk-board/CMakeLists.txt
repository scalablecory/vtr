cmake_minimum_required(VERSION 3.28)
project(vtr-desk-board VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# A computer with Linux as net::machine takes it (decision 0271).
vtr_library(NAME desk-board KIND hosted
  DEPS core coro time buffer pools random random-linux async-io executor crypto net-linux uring
  SOURCES src/network_card.cpp src/ctrl_c.cpp src/processor.cpp src/trouble.cpp)
# Each makes and deletes TAP devices: only in a network namespace of its own.
function(desk_board_netns_test name)
  vtr_test(NAME ${name} SOURCES tests/${name}.cpp DEPS desk-board net-config ${ARGN})
  if(TARGET ${name} AND VTR_URING_RUNS)
    set_tests_properties(${name} PROPERTIES DISABLED TRUE)
    add_test(NAME ${name}_netns COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/netns/run_in_netns.py --tap desk0 -- $<TARGET_FILE:${name}>)
    set_tests_properties(${name}_netns PROPERTIES LABELS "netns;build-target:${name}" TIMEOUT 60)
  endif()
endfunction()
desk_board_netns_test(desk_board_card_test)
desk_board_netns_test(desk_board_test)
vtr_benchmark(NAME desk_board_bench SOURCES benchmarks/desk_board_bench.cpp DEPS desk-board)
# The device's program on the desk. examples/plant-pot makes an image of the same one, with
# plant_pot_image.cpp.
vtr_example(NAME plant_pot_first SOURCES examples/plant_pot_first.cpp examples/plant_pot.hpp
  DEPS desk-board net-config web-server
  OUTPUT examples/plant_pot_first.out DRIVER examples/plant_pot_first.py)
# What a device meets on the desk: its network down, gone or taken, its server late, silent, full or
# changed, and Ctrl-C in each state.
if(TEST plant_pot_first_runs)
  add_test(NAME desk_board_troubles_netns COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/desk_board_troubles.py $<TARGET_FILE:plant_pot_first>)
  set_tests_properties(desk_board_troubles_netns PROPERTIES
    LABELS "netns;build-target:plant_pot_first" TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()
vtr_example(NAME plant_pot_hour SOURCES examples/plant_pot_hour.cpp examples/plant_pot.hpp
  DEPS net-config net-config-testing web-server OUTPUT examples/plant_pot_hour.out)
vtr_example(NAME who_speaks SOURCES examples/who_speaks.cpp DEPS desk-board
  OUTPUT examples/who_speaks.out DRIVER examples/who_speaks.py)
# Pay-for-use: a program with the card alone has nothing of the board's executor, network and
# random numbers, and one that does not ask for it nothing of Ctrl-C.
if(TARGET who_speaks AND VTR_BUILD_TESTS)
  foreach(check "who_speaks;desk_board_footprint;vtr::exec::"
                "desk_board_card_test;desk_board_no_signals_footprint;vtr::desk::ctrl_c")
    list(GET check 0 program)
    list(GET check 1 name)
    list(GET check 2 unwanted)
    add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:${program}>
      --require "vtr::desk::network_card" --forbid "${unwanted}"
      --forbid "vtr::random::" --forbid "vtr::net::stack")
    set_tests_properties(${name} PROPERTIES
      LABELS "footprint;build-target:${program}" TIMEOUT 60)
  endforeach()
endif()
foreach(name plant_pot_first who_speaks)
  if(TEST ${name}_runs) # tools/netns/example_net.py skips it where Linux gives no such network
    set_tests_properties(${name}_runs PROPERTIES SKIP_RETURN_CODE 77)
  endif()
endforeach()
