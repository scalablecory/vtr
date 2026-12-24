cmake_minimum_required(VERSION 3.28)
project(vtr-allocators-hosted VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME allocators-hosted KIND hosted DEPS allocators
  SOURCES src/mmap_provider.cpp src/mmap_huge.cpp)
# vtr::system-pages (decision 0113 item 5), which allocators links in a hosted build.
vtr_system_pages(SOURCES src/system_chunks.cpp)
vtr_test(NAME allocators_hosted_pages_test SOURCES tests/allocators_hosted_pages_test.cpp
  DEPS allocators-hosted)
vtr_test(NAME allocators_hosted_test SOURCES tests/mmap_provider_test.cpp DEPS allocators-hosted)
vtr_test(NAME allocators_hosted_huge_test SOURCES tests/allocators_hosted_huge_test.cpp
  DEPS allocators-hosted)
if(TARGET allocators_hosted_huge_test)
  # The test's own mmap, munmap, madvise and open stand in for a kernel with a reserved
  # pool, or with transparent huge pages off.
  target_link_options(allocators_hosted_huge_test PRIVATE
    LINKER:--wrap=mmap,--wrap=munmap,--wrap=madvise,--wrap=open)
endif()
# It shows the process's size, to which ThreadSanitizer adds memory of its own.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
  vtr_example(NAME mmap_example SOURCES examples/mmap_example.cpp DEPS allocators-hosted
    OUTPUT examples/mmap_example.out FOOTPRINT allocators-hosted)
endif()
vtr_benchmark(NAME mmap_bench SOURCES benchmarks/mmap_bench.cpp DEPS allocators-hosted)
