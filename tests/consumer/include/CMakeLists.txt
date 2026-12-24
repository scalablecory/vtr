cmake_minimum_required(VERSION 3.28)
project(hello LANGUAGES CXX)

include(vtr/cmake/vtr.cmake) # vtr is a copy of the repository
vtr_require(coro)
vtr_require(pools)

add_executable(hello hello.cpp)
target_link_libraries(hello PRIVATE vtr::coro vtr::pools)
