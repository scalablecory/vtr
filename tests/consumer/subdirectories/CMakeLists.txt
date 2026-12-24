cmake_minimum_required(VERSION 3.28)
project(hello LANGUAGES CXX)

# Two libraries that share a dependency (allocators), each added by its own directory.
add_subdirectory(vtr/libraries/core/coro)
add_subdirectory(vtr/libraries/core/pools)

add_executable(hello hello.cpp)
target_link_libraries(hello PRIVATE vtr::coro vtr::pools)
# A function of vtr.cmake, called where no file of the project has included it.
vtr_trace_names(TARGET hello APP_SOURCES hello.cpp)
