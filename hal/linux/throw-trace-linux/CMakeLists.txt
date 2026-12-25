cmake_minimum_required(VERSION 3.28)
project(vtr-throw-trace-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# throw-trace's capture on Linux (decision 0107 item 7): the runtime's ends of the capture,
# reached by ELF interposition rather than the linker's --wrap.
vtr_library(NAME throw-trace-linux KIND hosted DEPS throw-trace
  SOURCES src/interpose.cpp src/program.cpp)
target_link_libraries(vtr_throw_trace_linux PUBLIC ${CMAKE_DL_LIBS})

# What vtr::throw-trace-capture is on Linux (libraries/core/throw-trace's CMakeLists.txt):
# the program defines __cxa_throw and __cxa_allocate_exception as the capture's entry
# points, exported, so libstdc++.so's own calls bind to them too; this library is linked
# whole, since nothing names its __real___ ends before the capture's object is chosen.
add_library(vtr_throw_trace_linux_capture INTERFACE)
target_link_libraries(vtr_throw_trace_linux_capture INTERFACE
  "$<LINK_LIBRARY:WHOLE_ARCHIVE,vtr_throw_trace_linux>" vtr_throw_trace)
target_link_options(vtr_throw_trace_linux_capture INTERFACE
  LINKER:--defsym=__cxa_throw=__wrap___cxa_throw
  LINKER:--defsym=__cxa_allocate_exception=__wrap___cxa_allocate_exception
  LINKER:--export-dynamic-symbol=__cxa_throw
  LINKER:--export-dynamic-symbol=__cxa_allocate_exception)

vtr_test(NAME throw_trace_linux_test SOURCES tests/throw_trace_linux_test.cpp DEPS throw-trace-linux)
# The appended name table's reader, on files the test writes and on its own executable,
# whose table is appended after the link (vtr_trace_names, classed by the test's source).
vtr_test(NAME throw_trace_linux_appended_test SOURCES tests/throw_trace_linux_appended_test.cpp
  DEPS throw-trace-linux)
if(TARGET throw_trace_linux_appended_test)
  vtr_trace_names(TARGET throw_trace_linux_appended_test
    APP_SOURCES tests/throw_trace_linux_appended_test.cpp)
endif()
vtr_benchmark(NAME throw_trace_linux_bench SOURCES benchmarks/interpose_bench.cpp
  DEPS throw-trace-linux)
vtr_example(NAME throw_trace_linux_example SOURCES examples/interpose_example.cpp
  DEPS throw-trace-linux OUTPUT examples/interpose_example.out
  DRIVER examples/interpose_example.py FOOTPRINT throw-trace-linux)
if(TARGET throw_trace_linux_example)
  # Its driver names the frames with symbolize.py, from the debug information.
  target_compile_options(throw_trace_linux_example PRIVATE -g)
endif()
foreach(t throw_trace_linux_test throw_trace_linux_bench throw_trace_linux_example)
  if(TARGET ${t})
    target_link_libraries(${t} PRIVATE vtr_throw_trace_linux_capture)
  endif()
endforeach()
if(TARGET throw_trace_linux_test)
  # The test's own probe symbol, so a lookup from the library (after the executable in the
  # search order) has a name only the executable defines.
  target_link_options(throw_trace_linux_test PRIVATE
    LINKER:--export-dynamic-symbol=vtr_throw_trace_linux_probe)
endif()
