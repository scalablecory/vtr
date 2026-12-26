cmake_minimum_required(VERSION 3.28)
project(every_library LANGUAGES CXX)

include(vtr/cmake/vtr.cmake)

# All that a hosted build has. Configured; only the headers are compiled, and those not for
# Windows.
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

# Every public header of the libraries that run here, in one file, so that no two of them
# contradict each other. It is compiled (run.py builds no more of this project) with the
# compiler's extensions on, CMake's default (__int128 is an integral type then), and off,
# as vtr's own build has them. Not checked here: `native` components, which are for other
# processors and firmware, and those of hal/windows, which need Windows' own headers
# (plan/tools.md, G63).
if(WIN32)
  return()
endif()
set(not_here
  vtr/throw_trace/microsoft_abi.hpp         # Microsoft's C++ library
  vtr/allocators/testing/refuse_nth.hpp     # only in a vtr_test(... REFUSES_NTH)
  # A program's page source, as refused_frames.hpp is: a program has one of the two.
  vtr/allocators/testing/refusing_pages.hpp)
set(includes "")
set(text "")
foreach(kind portable driver hosted)
  vtr_registry_list(names components ${kind})
  foreach(name IN LISTS names)
    vtr_target_name(${name} target)
    get_target_property(real ${target} ALIASED_TARGET)
    if(real)
      set(target ${real})
    endif()
    get_target_property(dir ${target} SOURCE_DIR)
    list(APPEND includes ${dir}/include)
    file(GLOB_RECURSE headers RELATIVE ${dir}/include ${dir}/include/*.hpp)
    list(FILTER headers EXCLUDE REGEX "/detail/")
    list(REMOVE_ITEM headers ${not_here})
    foreach(header IN LISTS headers)
      string(APPEND text "#include <${header}>\n")
    endforeach()
  endforeach()
endforeach()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/headers.cpp "${text}")
foreach(extensions ON OFF)
  set(headers headers_extensions_${extensions})
  add_library(${headers} OBJECT ${CMAKE_CURRENT_BINARY_DIR}/headers.cpp)
  set_target_properties(${headers} PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS ${extensions})
  target_include_directories(${headers} PRIVATE ${includes})
  target_compile_options(${headers} PRIVATE -Wall -Wextra -Werror)
endforeach()
