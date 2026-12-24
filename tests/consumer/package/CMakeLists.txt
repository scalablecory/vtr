cmake_minimum_required(VERSION 3.28)
project(hello LANGUAGES CXX)

find_package(vtr-coro REQUIRED)
find_package(vtr-pools REQUIRED)

add_executable(hello hello.cpp)
target_link_libraries(hello PRIVATE vtr::coro vtr::pools)
