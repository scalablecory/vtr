cmake_minimum_required(VERSION 3.28)
project(vtr-desk-board VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# A computer with Linux as net::machine takes it (decision 0271).
vtr_library(NAME desk-board KIND hosted
  DEPS core coro time buffer pools random random-linux async-io executor uring
  SOURCES src/network_card.cpp src/ctrl_c.cpp src/trouble.cpp)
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
