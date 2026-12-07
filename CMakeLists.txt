cmake_minimum_required(VERSION 3.28)
project(vtr LANGUAGES CXX)
include(cmake/vtr.cmake)

# Every component is added through vtr_require so dependency order does not matter and
# standalone builds use the same code path.
set(VTR_PORTABLE_COMPONENTS core coro time buffer pools allocators)
set(VTR_HOSTED_COMPONENTS allocators-hosted)
set(VTR_NATIVE_COMPONENTS x86_64-uefi)

foreach(c IN LISTS VTR_PORTABLE_COMPONENTS)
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
