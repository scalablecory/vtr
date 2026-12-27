cmake_minimum_required(VERSION 3.28)
project(vtr-log-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME log-windows KIND hosted DEPS core log sync time SOURCES src/windows.cpp)
vtr_test(NAME log_windows_test SOURCES tests/log_windows_test.cpp DEPS log-windows)
vtr_test(NAME log_windows_panic_test SOURCES tests/log_windows_panic_test.cpp DEPS log-windows)
vtr_test(NAME log_windows_console_test SOURCES tests/log_windows_console_test.cpp DEPS log-windows)
# The pseudoconsole is newer than what the Windows headers offer by default.
if(TARGET log_windows_console_test)
  target_compile_definitions(log_windows_console_test
    PRIVATE _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000006)
endif()
vtr_benchmark(NAME log_windows_bench SOURCES benchmarks/log_windows_bench.cpp DEPS log-windows)
vtr_example(NAME log_windows_first SOURCES examples/log_windows_first.cpp DEPS log-system
  OUTPUT examples/log_windows_first.out)
