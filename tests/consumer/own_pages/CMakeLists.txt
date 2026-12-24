cmake_minimum_required(VERSION 3.28)
project(own_pages LANGUAGES CXX)

include(vtr/cmake/vtr.cmake)
vtr_require(pools)

# The program's own page source among its own files.
add_executable(own_file main.cpp source.cpp)
target_link_libraries(own_file PRIVATE vtr::pools)

# In a library that comes after vtr on the link line, being another library's dependency.
# The linker would take vtr's source first and say nothing: the property leaves it out.
add_library(source STATIC source.cpp)
target_compile_features(source PRIVATE cxx_std_23)
add_library(memory INTERFACE)
target_link_libraries(memory INTERFACE source)
add_executable(own_library main.cpp)
target_link_libraries(own_library PRIVATE vtr::pools memory)
set_target_properties(own_library PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)

# A program that takes no memory from vtr.
add_executable(takes_none takes_none.cpp)
target_link_libraries(takes_none PRIVATE vtr::pools)
