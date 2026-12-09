cmake_minimum_required(VERSION 3.28)
project(vtr LANGUAGES CXX)
include(cmake/vtr.cmake)

# Every component is added through vtr_require so dependency order does not matter and
# standalone builds use the same code path.
set(VTR_PORTABLE_COMPONENTS core wide fmath linalg random coro time buffer pools allocators async-io executor sync core-cache pci acpi ethernet ip udp tcp netstack dhcp mdns http ntp telemetry topology machine regs devicetree stability timebase robust estimation servo clocksim gpsdo color)
set(VTR_DRIVER_COMPONENTS virtio)
set(VTR_HOSTED_COMPONENTS allocators-hosted random-linux simulation topology-linux uring)
set(VTR_NATIVE_COMPONENTS x86_64 uefi x86_64-uefi aarch64 aarch64-uefi cortex_m mps2-an505)
# The platform a freestanding build composes (one architecture per build tree).
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
  set(VTR_PLATFORM aarch64-uefi)
  set(VTR_FREESTANDING_COMPONENTS aarch64 uefi aarch64-uefi)
elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  # The constrained profile (Cortex-M, phase 8): no firmware, no heap, no networking.
  set(VTR_PLATFORM mps2-an505)
  set(VTR_FREESTANDING_COMPONENTS cortex_m mps2-an505)
else()
  set(VTR_PLATFORM x86_64-uefi)
  set(VTR_FREESTANDING_COMPONENTS x86_64 uefi x86_64-uefi)
endif()

foreach(c IN LISTS VTR_PORTABLE_COMPONENTS VTR_DRIVER_COMPONENTS)
  vtr_require(${c})
endforeach()
if(NOT VTR_FREESTANDING)
  foreach(c IN LISTS VTR_HOSTED_COMPONENTS)
    vtr_require(${c})
  endforeach()
  # Native platforms contribute only host tests of their portable arithmetic here.
  foreach(c IN LISTS VTR_NATIVE_COMPONENTS)
    vtr_require(${c})
  endforeach()
else()
  foreach(c IN LISTS VTR_FREESTANDING_COMPONENTS)
    vtr_require(${c})
  endforeach()
endif()

if(VTR_FREESTANDING)
  add_library(vtr_freestanding_probe OBJECT tests/freestanding/probe.cpp)
  target_link_libraries(vtr_freestanding_probe PRIVATE vtr_sync vtr_executor vtr_buffer vtr_pools vtr_time vtr_coro
    vtr_async_io vtr_allocators vtr_warnings vtr_profile)

  # Every compiled portable library and driver, linked in whole against the platform
  # runtime, so a missing runtime symbol fails here (tests/freestanding/link_probe.cpp).
  set(probe_deps ${VTR_PLATFORM})
  set(probe_whole "")
  foreach(c IN LISTS VTR_PORTABLE_COMPONENTS VTR_DRIVER_COMPONENTS)
    vtr_target_name(${c} t)
    list(APPEND probe_deps ${c})
    get_target_property(type ${t} TYPE)
    if(type STREQUAL "STATIC_LIBRARY")
      list(APPEND probe_whole "$<TARGET_FILE:${t}>")
    endif()
  endforeach()
  vtr_image(NAME freestanding_link_probe SOURCES tests/freestanding/link_probe.cpp
    DEPS ${probe_deps})
  # --no-gc-sections: lld does not report undefined symbols in sections it discards.
  target_link_options(freestanding_link_probe PRIVATE "LINKER:--no-gc-sections"
    "LINKER:--whole-archive" ${probe_whole} "LINKER:--no-whole-archive")
  vtr_qemu_test(NAME freestanding_link_probe_qemu IMAGE freestanding_link_probe TIMEOUT 60
    EXPECT "freestanding link probe ok")
endif()

# The examples are networked compositions; the constrained profile has no network.
if(VTR_BUILD_EXAMPLES AND NOT VTR_PLATFORM STREQUAL "mps2-an505")
  add_subdirectory(examples/web-app "${CMAKE_BINARY_DIR}/vtr/web-app")
  add_subdirectory(examples/hosted-http-client "${CMAKE_BINARY_DIR}/vtr/hosted-http-client")
  add_subdirectory(examples/reverse-proxy "${CMAKE_BINARY_DIR}/vtr/reverse-proxy")
  add_subdirectory(examples/sntp-tool "${CMAKE_BINARY_DIR}/vtr/sntp-tool")
  add_subdirectory(examples/multicore-http "${CMAKE_BINARY_DIR}/vtr/multicore-http")
  add_subdirectory(examples/multiqueue-echo "${CMAKE_BINARY_DIR}/vtr/multiqueue-echo")
endif()

# Cross-library tests (tests/README.md).
vtr_test(NAME tcp_differential_test SOURCES tests/interoperability/tcp_differential.cpp
  DEPS netstack executor simulation)
if(TARGET tcp_differential_test)
  target_include_directories(tcp_differential_test PRIVATE libraries/net/netstack/tests)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  # Linux's TCP is reached through vtrtap0 in a network namespace.
  set_tests_properties(tcp_differential_test PROPERTIES DISABLED TRUE)
  add_test(NAME tcp_differential_netns COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/netns/run_in_netns.py --tap vtrtap0 --addr 10.0.0.1/24 --
    $<TARGET_FILE:tcp_differential_test>)
  set_tests_properties(tcp_differential_netns PROPERTIES LABELS netns TIMEOUT 300)
endif()
