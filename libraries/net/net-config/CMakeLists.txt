cmake_minimum_required(VERSION 3.28)
project(vtr-net-config VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME net-config KIND portable HEADER_ONLY
  DEPS core coro time buffer pools allocators random async-io executor sync ethernet ip netstack
       dhcp dhcp6 linklocal dns mdns network neighbors tcp)
vtr_test(NAME net_machine_test
  SOURCES tests/net_config_machine.cpp tests/net_config_machine_moves.cpp
          tests/net_config_machine_link.cpp tests/net_config_machine_card.cpp
          tests/net_config_machine_browser.cpp tests/net_config_machine_lossy.cpp
          tests/net_config_machine_line.cpp tests/net_config_machine_crowd.cpp
          tests/net_config_machine_disagree.cpp tests/net_config_names_contract.cpp
  DEPS net-config net-config-testing simulation TIMEOUT 60)
vtr_test(NAME net_config_test
  SOURCES tests/net_config_waits.cpp tests/net_config_leased.cpp tests/net_config_any.cpp
          tests/net_config_any6.cpp tests/net_config_judges.cpp
          tests/net_config_names.cpp tests/net_config_browser.cpp tests/net_config_resolver.cpp
  DEPS net-config net-config-testing simulation TIMEOUT 60)
vtr_test(NAME net_every_core_test
  SOURCES tests/net_config_every_core.cpp tests/net_config_every_core_places.cpp
          tests/net_config_every_core_card.cpp tests/net_config_every_core_full.cpp
          tests/net_config_every_core_shares.cpp tests/net_config_watched_board.cpp
  DEPS net-config net-config-testing simulation TIMEOUT 60)
vtr_test(NAME net_crew_threads_test SOURCES tests/net_config_crew_threads.cpp
  DEPS net-config random TIMEOUT 60)
vtr_fuzz(NAME net_config_received_frame_fuzz SOURCES fuzz/received_frame_fuzz.cpp DEPS net-config
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
foreach(example coffee_machine router_comes_later sensor_on_ipv6 net_config_cost
        coffee_and_neighbors coffee_beans)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp
              DEPS net-config net-config-testing OUTPUT examples/${example}.out)
endforeach()
vtr_example(NAME fridge_day SOURCES examples/fridge_day.cpp examples/lab.hpp
            DEPS net-config net-config-testing web-client OUTPUT examples/fridge_day.out)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # a TAP device, with dnsmasq at its other end
  vtr_example(NAME fridge_first SOURCES examples/fridge_first.cpp examples/fridge.hpp
              DEPS net-config web-client desk-board
              OUTPUT examples/fridge_first.out DRIVER examples/fridge_first.py)
  if(TEST fridge_first_runs) # tools/netns/example_net.py skips it where Linux gives no such
    set_tests_properties(fridge_first_runs PROPERTIES SKIP_RETURN_CODE 77) # network
  endif()
endif()
# Pay-for-use: a program with leased_address has nothing of the other protocols' clients.
if(TARGET coffee_machine AND NOT WIN32)
  add_test(NAME net_config_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:coffee_machine>
    --forbid "vtr::linklocal::" --forbid "vtr::dhcp6::client" --forbid "basic_any_address"
    --forbid "router_servers" --forbid "basic_service_browser" --forbid "vtr::dns::known_here"
    --forbid "vtr::net::resolver" --require "vtr::dhcp::client" --require "basic_leased_address")
  set_tests_properties(net_config_footprint PROPERTIES
    LABELS "footprint;build-target:coffee_machine" TIMEOUT 60)
endif()
vtr_benchmark(NAME net_config_bench SOURCES benchmarks/net_config_bench.cpp
              DEPS net-config net-config-testing)
