cmake_minimum_required(VERSION 3.28)
project(vtr LANGUAGES CXX)
include(cmake/vtr.cmake)

# Every component is added through vtr_require so dependency order does not matter and
# standalone builds use the same code path.
set(VTR_PORTABLE_COMPONENTS core coro time buffer pools allocators async-io executor sync pci acpi ethernet ip udp tcp netstack dhcp mdns http telemetry)
set(VTR_DRIVER_COMPONENTS virtio)
set(VTR_HOSTED_COMPONENTS allocators-hosted simulation uring)
set(VTR_NATIVE_COMPONENTS x86_64-uefi)

foreach(c IN LISTS VTR_PORTABLE_COMPONENTS VTR_DRIVER_COMPONENTS)
  vtr_require(${c})
endforeach()
if(NOT VTR_FREESTANDING)
  foreach(c IN LISTS VTR_HOSTED_COMPONENTS)
    vtr_require(${c})
  endforeach()
else()
  foreach(c IN LISTS VTR_NATIVE_COMPONENTS)
    vtr_require(${c})
  endforeach()
endif()

if(VTR_FREESTANDING)
  add_library(vtr_freestanding_probe OBJECT tests/freestanding/probe.cpp)
  target_link_libraries(vtr_freestanding_probe PRIVATE vtr_sync vtr_executor vtr_buffer vtr_pools vtr_time vtr_coro
    vtr_async_io vtr_allocators vtr_warnings vtr_profile)
endif()

if(VTR_BUILD_EXAMPLES)
  add_subdirectory(examples/web-app "${CMAKE_BINARY_DIR}/vtr/web-app")
endif()
