cmake_minimum_required(VERSION 3.28)
project(vtr-net-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME net-linux KIND hosted
  DEPS core coro time buffer random random-linux async-io executor crypto dns dns-linux uring network
    secrets secrets-linux topology-linux x509 x509-linux
  SOURCES src/console.cpp src/descriptors.cpp src/group_socket.cpp src/neighborhood.cpp
          src/processor.cpp src/secret_file.cpp src/system_cores.cpp src/system_network.cpp src/system_sockets.cpp)
# Each sets up a ring, and names uring for that: none is registered where there is no io_uring.
vtr_test(NAME net_linux_test SOURCES tests/net_linux_test.cpp DEPS net-linux uring)
vtr_test(NAME net_linux_cores_test SOURCES tests/net_linux_cores_test.cpp DEPS net-linux uring)
# It replaces operator new, as ThreadSanitizer's runtime does.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
  vtr_test(NAME net_linux_cores_memory_test SOURCES tests/net_linux_cores_memory_test.cpp
    DEPS net-linux uring)
endif()
# It has a pthread_create of its own, as the sanitizers' runtimes do.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  vtr_test(NAME net_linux_threads_test SOURCES tests/net_linux_threads_test.cpp
    DEPS net-linux uring)
endif()
vtr_test(NAME net_linux_start_test SOURCES tests/net_linux_start_test.cpp DEPS net-linux uring)
vtr_test(NAME net_linux_descriptors_test SOURCES tests/net_linux_descriptors_test.cpp
  DEPS net-linux uring)
vtr_test(NAME net_linux_without_ipv6_test SOURCES tests/net_linux_without_ipv6_test.cpp
  DEPS net-linux uring ntp-keeper)
vtr_test(NAME net_linux_console_test SOURCES tests/net_linux_console_test.cpp DEPS net-linux uring)
vtr_test(NAME net_linux_secret_file_test SOURCES tests/net_linux_secret_file_test.cpp
  DEPS net-linux)
# It changes links and speaks to the group of multicast DNS: only in a namespace without a way out.
vtr_test(NAME net_linux_links_test SOURCES tests/net_linux_links_test.cpp
  DEPS net-linux uring neighbors)
if(TARGET net_linux_links_test AND VTR_URING_RUNS)
  set_tests_properties(net_linux_links_test PROPERTIES DISABLED TRUE)
  add_test(NAME net_linux_links_netns COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/netns/run_in_netns.py --dummy home0 --addr 10.77.0.1/24 --addr6 fd77::1/64
    -- $<TARGET_FILE:net_linux_links_test>)
  set_tests_properties(net_linux_links_netns PROPERTIES
    LABELS "netns;build-target:net_linux_links_test" TIMEOUT 60)
  # A program beside the system's own responder, in namespaces of the script's.
  add_executable(net_linux_coffee tests/net_linux_coffee.cpp)
  target_link_libraries(net_linux_coffee PRIVATE vtr::net-linux vtr::neighbors)
  _vtr_link_common(net_linux_coffee)
  foreach(manner same-first same-later same-second other)
    add_test(NAME net_linux_beside_avahi_${manner} COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/net_linux_beside_avahi.py
      $<TARGET_FILE:net_linux_coffee> ${manner})
    set_tests_properties(net_linux_beside_avahi_${manner} PROPERTIES
      LABELS "netns;build-target:net_linux_coffee" TIMEOUT 120 SKIP_RETURN_CODE 77)
  endforeach()
  # A program that finds a printer, which avahi is.
  add_executable(net_linux_printers tests/net_linux_printers.cpp)
  target_link_libraries(net_linux_printers PRIVATE vtr::net-linux vtr::neighbors)
  _vtr_link_common(net_linux_printers)
  add_test(NAME net_linux_printers_avahi COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/net_linux_printers.py $<TARGET_FILE:net_linux_printers>)
  set_tests_properties(net_linux_printers_avahi PROPERTIES
    LABELS "netns;build-target:net_linux_printers" TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()
vtr_benchmark(NAME net_linux_bench SOURCES benchmarks/net_linux_bench.cpp DEPS net-linux)
vtr_example(NAME net_linux_first SOURCES examples/net_linux_first.cpp DEPS net-linux uring
  OUTPUT examples/net_linux_first.out DRIVER examples/net_linux_first.py FOOTPRINT net-linux)
vtr_example(NAME whos_there SOURCES examples/whos_there.cpp examples/knock.hpp
  DEPS net-linux uring OUTPUT examples/whos_there.out DRIVER examples/whos_there.py)
vtr_example(NAME ticket_machine SOURCES examples/ticket_machine.cpp DEPS net-linux uring
  OUTPUT examples/ticket_machine.out DRIVER examples/ticket_machine.py)
vtr_example(NAME net_app_test SOURCES examples/net_app_test.cpp examples/knock.hpp
  DEPS network-testing OUTPUT examples/net_app_test.out)
vtr_example(NAME thermometer_test SOURCES examples/thermometer_test.cpp
  DEPS network-testing OUTPUT examples/thermometer_test.out)
vtr_example(NAME net_linux_cost SOURCES examples/net_linux_cost.cpp DEPS net-linux uring
  OUTPUT examples/net_linux_cost.out)
