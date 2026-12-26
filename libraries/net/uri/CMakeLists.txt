cmake_minimum_required(VERSION 3.28)
project(vtr-uri VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME uri KIND portable DEPS core arena
  SOURCES src/uri.cpp src/percent.cpp src/normalize.cpp src/encode.cpp src/origin.cpp
    src/mistake.cpp src/redirect.cpp)
vtr_test(NAME uri_test SOURCES tests/uri_test.cpp DEPS uri)
vtr_test(NAME uri_text_test SOURCES tests/uri_text_test.cpp DEPS uri)
vtr_test(NAME uri_origin_test SOURCES tests/uri_origin_test.cpp DEPS uri)
# The table of links that uri_origin_test reads, in a headless browser; skipped without one.
if(VTR_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME uri_browser_test COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/browser/run_page.py
    --mount / ${CMAKE_CURRENT_SOURCE_DIR}/tests/browser links.html)
  set_tests_properties(uri_browser_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120
    LABELS build-nothing)
endif()
vtr_test(NAME uri_redirect_test SOURCES tests/uri_redirect_test.cpp DEPS uri)
vtr_test(NAME uri_resolve_test SOURCES tests/uri_resolve_test.cpp DEPS uri)
vtr_fuzz(NAME uri_fuzz SOURCES fuzz/uri_fuzz.cpp DEPS uri CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME uri_bench SOURCES benchmarks/uri_bench.cpp DEPS uri)
vtr_example(NAME uri_first SOURCES examples/uri_first.cpp DEPS uri
  OUTPUT examples/uri_first.out DRIVER examples/uri_first.py)
vtr_example(NAME uri_links SOURCES examples/uri_links.cpp DEPS uri
  OUTPUT examples/uri_links.out)
vtr_example(NAME uri_login SOURCES examples/uri_login.cpp DEPS uri
  OUTPUT examples/uri_login.out)
vtr_example(NAME uri_files SOURCES examples/uri_files.cpp DEPS uri arena
  OUTPUT examples/uri_files.out FOOTPRINT uri)
