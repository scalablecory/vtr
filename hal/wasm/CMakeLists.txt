cmake_minimum_required(VERSION 3.28)
project(vtr-wasm VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "wasm32")
  include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr-wasm.cmake)
  vtr_library(NAME wasm KIND machine DEPS core SOURCES src/runtime.cpp src/no_exceptions.cpp)

  vtr_wasm_module(NAME wasm_probe SOURCES tests/probe.cpp DEPS wasm)
  vtr_browser_test(NAME wasm_probe_test PAGE tests/probe_test.html MODULES wasm_probe
    EXPECT tests/probe_test.txt)
  vtr_wasm_module(NAME wasm_greeting SOURCES examples/greeting.cpp DEPS wasm)
  vtr_browser_test(NAME wasm_greeting_test PAGE tests/greeting_test.html MODULES wasm_greeting
    FILES examples/greeting.html EXPECT examples/greeting.out)

  # A module that throws, and one that only catches: neither links, and the linker says why.
  if(VTR_BUILD_TESTS)
    foreach(what throws catches)
      add_library(wasm_${what} OBJECT tests/throws.cpp)
      target_link_libraries(wasm_${what} PRIVATE vtr_wasm vtr_warnings vtr_profile)
      add_test(NAME wasm_${what}_refused COMMAND ${CMAKE_CXX_COMPILER}
        --target=wasm32-unknown-unknown ${VTR_WASM_LINK_OPTIONS} $<TARGET_OBJECTS:wasm_${what}>
        $<TARGET_FILE:vtr_wasm> -o ${CMAKE_CURRENT_BINARY_DIR}/${what}.wasm)
      set_tests_properties(wasm_${what}_refused PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION
        "undefined symbol: this_module_throws_or_catches_and_exceptions_are_not_built_for_wasm")
      _vtr_build_target(wasm_${what}_refused wasm_${what})
      _vtr_build_target(wasm_${what}_refused vtr_wasm)
    endforeach()
    target_compile_definitions(wasm_catches PRIVATE VTR_CATCHES)
  endif()
elseif(NOT VTR_FREESTANDING)
  # On a host: the parts that are not WebAssembly's own.
  vtr_library(NAME wasm KIND machine HEADER_ONLY DEPS core)
  vtr_test(NAME wasm_module_test SOURCES tests/wasm_module_test.cpp DEPS wasm random)
  vtr_benchmark(NAME wasm_bench SOURCES benchmarks/wasm_bench.cpp DEPS wasm)
endif()
