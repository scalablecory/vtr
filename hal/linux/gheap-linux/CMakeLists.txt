cmake_minimum_required(VERSION 3.28)
project(vtr-gheap-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME gheap-linux KIND hosted HEADER_ONLY
  DEPS core allocators allocators-hosted gheap random-linux)
vtr_test(NAME gheap_linux_test SOURCES tests/gheap_linux_test.cpp DEPS gheap-linux)
vtr_example(NAME gheap_linux_first SOURCES examples/gheap_linux_first.cpp DEPS gheap-linux
  OUTPUT examples/gheap_linux_first.out FOOTPRINT gheap-linux)
vtr_example(NAME gheap_linux_frugal SOURCES examples/gheap_linux_frugal.cpp DEPS gheap-linux
  OUTPUT examples/gheap_linux_frugal.out)
vtr_example(NAME gheap_linux_idle SOURCES examples/gheap_linux_idle.cpp DEPS gheap-linux
  OUTPUT examples/gheap_linux_idle.out)
vtr_example(NAME gheap_linux_pages SOURCES examples/gheap_linux_pages.cpp DEPS gheap-linux
  OUTPUT examples/gheap_linux_pages.out)
# This one is about glibc's malloc, and a sanitizer has its own.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  vtr_example(NAME gheap_linux_malloc SOURCES examples/gheap_linux_malloc.cpp DEPS gheap-linux
    OUTPUT examples/gheap_linux_malloc.out)
endif()
vtr_benchmark(NAME gheap_linux_bench SOURCES benchmarks/gheap_linux_bench.cpp DEPS gheap-linux)
# Beside the C library's malloc and the allocators installed here, which it finds at run time.
vtr_benchmark(NAME gheap_compare SOURCES benchmarks/gheap_compare.cpp DEPS gheap-linux)
