cmake_minimum_required(VERSION 3.28)
project(vtr-hyperv-board VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# A virtual machine on Hyper-V as net::machine takes it (decision 0269). x86-64 only, as hyperv.
set(hyperv_board_deps core allocators coro time buffer pools random async-io executor crypto
  net-config hyperv)
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
  vtr_library(NAME hyperv-board KIND machine HEADER_ONLY DEPS ${hyperv_board_deps} x86_64)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  # On an x86-64 host: on the simulated host, in the simulated office (testing/board.hpp).
  vtr_library(NAME hyperv-board KIND machine HEADER_ONLY
    DEPS ${hyperv_board_deps} x86_64 simulation net-config-testing)
  vtr_test(NAME hyperv_board_test SOURCES tests/hyperv_board_test.cpp DEPS hyperv-board network
    TIMEOUT 60)
  vtr_test(NAME hyperv_board_silence_test SOURCES tests/hyperv_board_silence_test.cpp
    DEPS hyperv-board network dhcp6 TIMEOUT 60)
  vtr_test(NAME hyperv_board_off_test SOURCES tests/hyperv_board_off_test.cpp
    DEPS hyperv-board network TIMEOUT 60)
  vtr_test(NAME hyperv_board_cores_test SOURCES tests/hyperv_board_cores_test.cpp
    DEPS hyperv-board network TIMEOUT 60)
  vtr_test(NAME hyperv_board_lanes_test SOURCES tests/hyperv_board_lanes_test.cpp
    DEPS hyperv-board network TIMEOUT 60)
  vtr_test(NAME hyperv_board_sleep_test SOURCES tests/hyperv_board_sleep_test.cpp
    DEPS hyperv-board network TIMEOUT 60)
  # The same with a thread for each core. ThreadSanitizer (linux-tsan) is its judge of races.
  vtr_test(NAME hyperv_board_threads_test SOURCES tests/hyperv_board_threads_test.cpp
    DEPS hyperv-board network TIMEOUT 60)
  vtr_test(NAME hyperv_board_memory_test SOURCES tests/hyperv_board_memory_test.cpp
    DEPS hyperv-board network REFUSES_NTH TIMEOUT 60)
  if(NOT WIN32) # a process for each machine, which Windows starts the whole test for
    vtr_test(NAME hyperv_board_random_test SOURCES tests/hyperv_board_random_test.cpp
      DEPS hyperv-board network TIMEOUT 60)
  endif()
  vtr_benchmark(NAME hyperv_board_bench SOURCES benchmarks/hyperv_board_bench.cpp
    DEPS hyperv-board network)
  set(clipboard_deps hyperv-board network web-server web-json)
  vtr_example(NAME clipboard_day DEPS ${clipboard_deps} OUTPUT examples/clipboard_day.out
    SOURCES examples/clipboard_day.cpp examples/clipboard.hpp examples/clipboard_page.hpp)
  vtr_test(NAME hyperv_board_clipboard_test SOURCES tests/hyperv_board_clipboard_test.cpp
    DEPS ${clipboard_deps} network-testing)
  # Its page in a headless browser; skipped without one.
  if(VTR_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
    add_test(NAME hyperv_board_clipboard_page_test COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/browser/run_page.py --mount / ${CMAKE_CURRENT_SOURCE_DIR}/tests/browser
      --mount /clipboard_page.hpp ${CMAKE_CURRENT_SOURCE_DIR}/examples/clipboard_page.hpp
      clipboard_test.html)
    set_tests_properties(hyperv_board_clipboard_page_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120
      LABELS build-nothing)
  endif()
endif()
vtr_example(NAME clipboard_image BOARD x86_64 SOURCES examples/clipboard_image.cpp
  DEPS hyperv-board network web-server web-json)
