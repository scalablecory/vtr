cmake_minimum_required(VERSION 3.28)
project(every_library LANGUAGES CXX)

include(vtr/cmake/vtr.cmake)

# All that a hosted build has. Configured, never built.
set(kinds portable driver hosted native)
if(WIN32)
  set(kinds windows)
endif()
foreach(kind IN LISTS kinds)
  vtr_registry_list(names components ${kind})
  foreach(name IN LISTS names)
    vtr_require(${name})
  endforeach()
endforeach()

# What came with them that is none of vtr's libraries: a test, a fuzz target, a benchmark, an
# example, a probe, a generated file, the test harness. An interface library with no kind
# builds nothing and only carries flags (vtr_warnings). Two libraries are not made by
# vtr_library, which gives the kind.
set(also_libraries vtr_system_pages vtr_malloc_shim_preload)
function(strangers dir out)
  set(found "")
  get_property(targets DIRECTORY ${dir} PROPERTY BUILDSYSTEM_TARGETS)
  foreach(target IN LISTS targets)
    get_target_property(type ${target} TYPE)
    get_target_property(kind ${target} VTR_KIND)
    if(kind STREQUAL "tool" OR (NOT kind AND NOT type STREQUAL "INTERFACE_LIBRARY"
       AND NOT target IN_LIST also_libraries))
      list(APPEND found ${target})
    endif()
  endforeach()
  get_property(below DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
  foreach(sub IN LISTS below)
    strangers(${sub} more)
    list(APPEND found ${more})
  endforeach()
  set(${out} ${found} PARENT_SCOPE)
endfunction()

strangers(${CMAKE_CURRENT_SOURCE_DIR} found)
if(found)
  list(JOIN found " " found)
  message(FATAL_ERROR "vtr builds more than its libraries in the project: ${found}")
endif()
