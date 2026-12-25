# The bakery's order (../throw_trace_example.cpp) in a project of its own, which
# tests/consumer/run.py builds and runs.
# guide: project
cmake_minimum_required(VERSION 3.28)
project(bakery LANGUAGES CXX)

include(vtr/cmake/vtr.cmake) # vtr is a copy of the repository
vtr_require(throw-trace)

add_executable(bakery bakery.cpp)
vtr_throw_trace(bakery) # it knows where its exceptions were thrown
# guide: end
