cmake_minimum_required(VERSION 3.28)
project(vtr-hatproto VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME hatproto KIND portable HEADER_ONLY DEPS core charconv)
vtr_test(NAME hatproto_test SOURCES tests/hatproto_test.cpp DEPS hatproto)
vtr_fuzz(NAME hatproto_frame_fuzz SOURCES fuzz/frame_fuzz.cpp DEPS hatproto
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/frame_corpus)
vtr_fuzz(NAME hatproto_command_fuzz SOURCES fuzz/command_fuzz.cpp DEPS hatproto
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/command_corpus)
vtr_benchmark(NAME hatproto_bench SOURCES benchmarks/hatproto_bench.cpp DEPS hatproto)
vtr_example(NAME hatproto_example SOURCES examples/round_trip.cpp DEPS hatproto
            RUN FOOTPRINT hatproto)
