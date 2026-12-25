cmake_minimum_required(VERSION 3.28)
project(vtr-throw-trace-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# throw-trace's capture on Windows (decision 0230): functions of the static C++ runtime
# replaced by the linker.
include(${CMAKE_CURRENT_LIST_DIR}/linker.cmake)
vtr_library(NAME throw-trace-windows KIND hosted DEPS throw-trace SOURCES src/capture.cpp)

# What vtr::throw-trace-capture is on Windows (libraries/core/throw-trace's CMakeLists.txt).
# The names are src/capture.cpp's. The library is linked whole: nothing names its functions
# before the linker replaces the runtime's.
add_library(vtr_throw_trace_windows_capture INTERFACE)
# What names a place for throw_trace::print, from the program's .pdb file: not linked whole,
# so that only a program that prints loads dbghelp.dll.
add_library(vtr_throw_trace_windows_places STATIC src/places.cpp)
target_link_libraries(vtr_throw_trace_windows_places PUBLIC vtr_throw_trace dbghelp
  PRIVATE vtr_warnings vtr_profile)
target_link_libraries(vtr_throw_trace_windows_capture INTERFACE
  "$<LINK_LIBRARY:WHOLE_ARCHIVE,vtr_throw_trace_windows>" vtr_throw_trace
  vtr_throw_trace_windows_places)
set(wrapped _CxxThrowException __DestructExceptionObject RaiseException
  ?__ExceptionPtrCurrentException@@YAXPEAX@Z ?__ExceptionPtrRethrow@@YAXPEBX@Z
  ?__ExceptionPtrDestroy@@YAXPEAX@Z ?__ExceptionPtrAssign@@YAXPEAXPEBX@Z)
list(TRANSFORM wrapped PREPEND "/wrap:")
foreach(option IN LISTS wrapped)
  target_link_options(vtr_throw_trace_windows_capture INTERFACE "LINKER:${option}")
endforeach()

vtr_test(NAME throw_trace_windows_test SOURCES tests/throw_trace_windows_test.cpp
  DEPS throw-trace-windows)
vtr_example(NAME throw_trace_windows_example SOURCES examples/throw_trace_windows_example.cpp
  DEPS throw-trace-windows OUTPUT examples/throw_trace_windows_example.out)
vtr_example(NAME throw_trace_windows_first SOURCES examples/throw_trace_windows_first.cpp
  DEPS throw-trace-windows OUTPUT examples/throw_trace_windows_first.out
  DRIVER ../../../libraries/core/throw-trace/examples/on_terminal.py)
if(TARGET throw_trace_windows_first)
  vtr_throw_trace(throw_trace_windows_first)
endif()
vtr_benchmark(NAME throw_trace_windows_bench SOURCES benchmarks/throw_bench.cpp
  DEPS throw-trace-windows core)
vtr_benchmark(NAME throw_untraced_windows_bench SOURCES benchmarks/throw_bench.cpp DEPS core)
foreach(t throw_trace_windows_test throw_trace_windows_example throw_trace_windows_bench)
  if(TARGET ${t})
    target_link_libraries(${t} PRIVATE vtr_throw_trace_windows_capture)
  endif()
endforeach()

# The footprint gate: the benchmark linked without the capture has none of it. A Windows
# program has no symbol table, so the names come from its .pdb file; `main` among them shows
# that they were read, and the program with the capture that the pattern finds it. (The
# top-level project turns off tests with "footprint" in their name on Windows.)
if(VTR_BUILD_TESTS AND TARGET throw_untraced_windows_bench)
  foreach(t throw_trace_windows_bench throw_untraced_windows_bench)
    target_compile_options(${t} PRIVATE -g)
    target_link_options(${t} PRIVATE LINKER:/debug)
  endforeach()
  add_test(NAME throw_trace_windows_unselected
    COMMAND llvm-pdbutil-20 dump -publics $<TARGET_PDB_FILE:throw_untraced_windows_bench>)
  set_tests_properties(throw_trace_windows_unselected PROPERTIES TIMEOUT 60
    PASS_REGULAR_EXPRESSION "`main`" FAIL_REGULAR_EXPRESSION "__wrap_;throw_trace_on"
    LABELS "build-target:throw_untraced_windows_bench")
  add_test(NAME throw_trace_windows_selected
    COMMAND llvm-pdbutil-20 dump -publics $<TARGET_PDB_FILE:throw_trace_windows_bench>)
  set_tests_properties(throw_trace_windows_selected PROPERTIES TIMEOUT 60
    PASS_REGULAR_EXPRESSION "__wrap__CxxThrowException"
    LABELS "build-target:throw_trace_windows_bench")
endif()

if(VTR_BUILD_TESTS AND TARGET throw_trace_windows_test)
  # Builds that must fail, each with the words it must fail with. All link the program that
  # calls find() (throw_trace_needs_capture.cpp).
  separate_arguments(flags UNIX_COMMAND "${CMAKE_CXX_FLAGS}")
  set(probe ${CMAKE_CXX_COMPILER} --target=${CMAKE_CXX_COMPILER_TARGET} ${flags} -std=c++23
    -fuse-ld=lld -I${VTR_ROOT}/libraries/core/throw-trace/include
    -I${CMAKE_CURRENT_SOURCE_DIR}/include)
  set(finds ${VTR_ROOT}/libraries/core/throw-trace/tests/throw_trace_needs_capture.cpp)
  set(capture -Xlinker "/WHOLEARCHIVE:$<TARGET_FILE:vtr_throw_trace_windows>"
    $<TARGET_FILE:vtr_throw_trace>)
  # `renamed` is what a runtime without one of the names comes to: the linker has nothing to
  # wrap.
  set(options "")
  set(renamed "")
  foreach(option IN LISTS wrapped)
    list(APPEND options -Xlinker ${option})
    if(NOT option STREQUAL "/wrap:__DestructExceptionObject")
      list(APPEND renamed -Xlinker ${option})
    endif()
  endforeach()
  function(throw_trace_refused name words)
    add_test(NAME throw_trace_windows_${name} COMMAND ${ARGN})
    set_tests_properties(throw_trace_windows_${name} PROPERTIES
      PASS_REGULAR_EXPRESSION "${words}" TIMEOUT 60)
    if(name MATCHES "_dll_build|_link_exe|_dll_setting")
      set_property(TEST throw_trace_windows_${name} APPEND PROPERTY LABELS build-nothing)
    else()
      set_property(TEST throw_trace_windows_${name} APPEND PROPERTY LABELS
        "build-target:throw_trace_windows_test")
    endif()
  endfunction()
  # The gate builds the target that the output is named for, without its extension.
  set(out -o ${CMAKE_CURRENT_BINARY_DIR}/throw_trace_windows_test)
  throw_trace_refused(needs_capture "undefined symbol: .*vtr::throw_trace::find"
    ${probe} -fms-runtime-lib=static ${finds} $<TARGET_FILE:vtr_throw_trace> ${out}.refused_1)
  throw_trace_refused(needs_wraps "undefined symbol: .*__real__CxxThrowException"
    ${probe} -fms-runtime-lib=static ${finds} ${capture} ${out}.refused_2)
  throw_trace_refused(needs_every_name "undefined symbol: .*__real___DestructExceptionObject"
    ${probe} -fms-runtime-lib=static ${finds} ${capture} ${renamed} ${out}.refused_3)
  throw_trace_refused(refuses_dll_program "mismatch detected for 'RuntimeLibrary'"
    ${probe} -fms-runtime-lib=dll ${finds} ${capture} ${options} ${out}.refused_4)
  throw_trace_refused(refuses_dll_build "needs the static C\\+\\+ runtime"
    ${probe} -fms-runtime-lib=dll -fsyntax-only ${CMAKE_CURRENT_SOURCE_DIR}/src/capture.cpp)
  throw_trace_refused(refuses_link_exe "needs LLVM's lld-link"
    ${CMAKE_COMMAND} -DCMAKE_LINKER_TYPE=MSVC -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
    -P ${CMAKE_CURRENT_SOURCE_DIR}/linker.cmake)
  throw_trace_refused(refuses_dll_setting "needs the static C\\+\\+ runtime"
    ${CMAKE_COMMAND} -DCMAKE_LINKER_TYPE=LLD -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL
    -P ${CMAKE_CURRENT_SOURCE_DIR}/linker.cmake)
  # The control: the same command with nothing left out links.
  add_test(NAME throw_trace_windows_links COMMAND ${probe} -fms-runtime-lib=static ${finds}
    ${capture} ${options} ${out}.links)
  set_tests_properties(throw_trace_windows_links PROPERTIES TIMEOUT 60)
  set_property(TEST throw_trace_windows_links APPEND PROPERTY LABELS
    "build-target:throw_trace_windows_test")
endif()
