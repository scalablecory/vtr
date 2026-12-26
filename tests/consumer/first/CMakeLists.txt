cmake_minimum_required(VERSION 3.28)
project(settings LANGUAGES CXX)

include(vtr/cmake/vtr.cmake) # vtr is a copy of the repository
vtr_require(json)

add_executable(settings settings.cpp)
target_link_libraries(settings PRIVATE vtr::json)
