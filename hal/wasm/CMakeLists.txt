cmake_minimum_required(VERSION 3.28)
project(vtr-wasm VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "wasm32")
  include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr-wasm.cmake)
  vtr_library(NAME wasm KIND machine DEPS core SOURCES src/runtime.cpp src/no_exceptions.cpp)

  vtr_wasm_module(NAME wasm_probe SOURCES tests/wasm_probe.cpp DEPS wasm)
  vtr_browser_test(NAME wasm_probe_test PAGE tests/probe_test.html MODULES wasm_probe
    EXPECT tests/probe_test.txt)
  vtr_wasm_module(NAME wasm_greeting SOURCES examples/greeting.cpp DEPS wasm)
  vtr_browser_test(NAME wasm_greeting_test PAGE tests/greeting_test.html MODULES wasm_greeting
    FILES examples/greeting.html EXPECT examples/greeting.out)
  vtr_wasm_module(NAME wasm_moon SOURCES examples/moon.cpp DEPS wasm fmath)
  vtr_browser_test(NAME wasm_moon_test PAGE tests/moon_test.html MODULES wasm_moon
    FILES examples/moon.html EXPECT tests/moon_test.txt)

  # A module that throws, and one that only catches: neither links, and the linker says why.
  if(VTR_BUILD_TESTS)
    foreach(name wasm_throws wasm_catches)
      add_library(${name} OBJECT tests/wasm_throws.cpp)
      target_link_libraries(${name} PRIVATE vtr_wasm vtr_warnings vtr_profile)
      add_test(NAME ${name}_refused COMMAND ${CMAKE_CXX_COMPILER}
        --target=wasm32-unknown-unknown ${VTR_WASM_LINK_OPTIONS} $<TARGET_OBJECTS:${name}>
        $<TARGET_FILE:vtr_wasm> -o ${CMAKE_CURRENT_BINARY_DIR}/${name}.wasm)
      set_tests_properties(${name}_refused PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION
        "undefined symbol: this_module_throws_or_catches_and_exceptions_are_not_built_for_wasm")
      _vtr_build_target(${name}_refused ${name})
      _vtr_build_target(${name}_refused vtr_wasm)
    endforeach()
    target_compile_definitions(wasm_catches PRIVATE VTR_CATCHES)
  endif()
elseif(NOT VTR_FREESTANDING)
  # On a host: the parts that are not WebAssembly's own.
  vtr_library(NAME wasm KIND machine HEADER_ONLY DEPS core)
  vtr_test(NAME wasm_module_test SOURCES tests/wasm_module_test.cpp DEPS wasm random)
  vtr_example(NAME wasm_greeting_native
    SOURCES examples/greeting.cpp examples/greeting_native.cpp DEPS wasm
    OUTPUT examples/greeting.out FOOTPRINT wasm)
  vtr_benchmark(NAME wasm_bench SOURCES benchmarks/wasm_bench.cpp DEPS wasm)
endif()
