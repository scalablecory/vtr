# WebAssembly modules and their tests in a headless browser (decision 0238), for the preset
# `wasm`.
include_guard(GLOBAL)

# What a module is linked with. The entry point, _initialize (hal/wasm/src/runtime.cpp), runs
# the constructors. The stack is below the data, so that a full one traps and does not write
# over it. wasm-opt, which Clang runs when it finds one, is not a tool of this tree.
set(VTR_WASM_LINK_OPTIONS -nostdlib -fuse-ld=/usr/bin/wasm-ld-20 --no-wasm-opt
  -Wl,--entry=_initialize -Wl,--stack-first -Wl,-z,stack-size=524288 -Wl,--strip-all
  CACHE INTERNAL "What a WebAssembly module is linked with")

# vtr_wasm_module(NAME name SOURCES ... DEPS ...): the module <name>.wasm, whose exports are
# the functions marked VTR_WASM_EXPORT (vtr/wasm/module.hpp).
function(vtr_wasm_module)
  cmake_parse_arguments(A "" "NAME" "SOURCES;DEPS" ${ARGN})
  set(deps "")
  foreach(d IN LISTS A_DEPS)
    vtr_require(${d})
    vtr_target_name(${d} dt)
    list(APPEND deps ${dt})
  endforeach()
  add_executable(${A_NAME} ${A_SOURCES})
  set_target_properties(${A_NAME} PROPERTIES SUFFIX .wasm)
  target_link_libraries(${A_NAME} PRIVATE ${deps} vtr_wasm)
  target_link_options(${A_NAME} PRIVATE ${VTR_WASM_LINK_OPTIONS})
  _vtr_link_common(${A_NAME})
endfunction()

# vtr_browser_benchmark(NAME name SOURCES ... DEPS ...): the benchmark of the program <name>
# (vtr_benchmark on the hosts, of the same sources) as a module, <name>_browser.wasm, and its smoke
# run in a browser, <name>_browser_smoke. tools/perf/browser_bench.py <name> runs both, and puts
# their numbers beside each other. It is optimized for speed, as a module is whose work is worth
# measuring; the preset is for size.
function(vtr_browser_benchmark)
  cmake_parse_arguments(A "" "NAME" "SOURCES;DEPS" ${ARGN})
  if(NOT VTR_BUILD_BENCHMARKS)
    return()
  endif()
  set(module ${A_NAME}_browser)
  vtr_wasm_module(NAME ${module} SOURCES ${A_SOURCES} DEPS wasm bench ${A_DEPS})
  target_compile_options(${module} PRIVATE -O3)
  if(VTR_BUILD_TESTS)
    add_test(NAME ${module}_smoke COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/browser/run_page.py
      --mount / ${VTR_ROOT}/tools/bench/page --mount /module.js ${VTR_ROOT}/hal/wasm/page/module.js
      --mount /bench.wasm $<TARGET_FILE:${module}> bench.html?quick)
    set_tests_properties(${module}_smoke PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    _vtr_build_target(${module}_smoke ${module})
  endif()
endfunction()

# vtr_browser_test(NAME name PAGE dir/page.html MODULES target... [FILES file...]
#   [EXPECT file] [SCREEN srgb|p3] [RUNNER]): opens the page in a headless browser and passes when
# it reports success (tools/browser/run_page.py), and with EXPECT when what it reports is the
# file's text. SCREEN is what the browser takes its screen for. RUNNER makes a second test,
# <name>_runner, of the same page and text at the address ?runner: `letters` of
# tools/browser/page.js gives the page the letters of GitHub's runner. At the page's address are the
# files of its directory, each module as /<target>.wasm, each of FILES by its name, and /module.js.
# Skipped where there is no browser.
function(vtr_browser_test)
  cmake_parse_arguments(A "RUNNER" "NAME;PAGE;EXPECT;SCREEN" "MODULES;FILES" ${ARGN})
  if(NOT VTR_BUILD_TESTS)
    return()
  endif()
  get_filename_component(page ${CMAKE_CURRENT_SOURCE_DIR}/${A_PAGE} ABSOLUTE)
  get_filename_component(dir ${page} DIRECTORY)
  get_filename_component(page ${page} NAME)
  set(options --mount / ${dir} --mount /module.js ${VTR_ROOT}/hal/wasm/page/module.js)
  foreach(f IN LISTS A_FILES)
    get_filename_component(name ${f} NAME)
    list(APPEND options --mount /${name} ${CMAKE_CURRENT_SOURCE_DIR}/${f})
  endforeach()
  foreach(m IN LISTS A_MODULES)
    list(APPEND options --mount /${m}.wasm $<TARGET_FILE:${m}>)
  endforeach()
  if(A_EXPECT)
    list(APPEND options --expect ${CMAKE_CURRENT_SOURCE_DIR}/${A_EXPECT})
  endif()
  if(A_SCREEN)
    list(APPEND options --screen ${A_SCREEN})
  endif()
  set(queries "none")
  if(A_RUNNER)
    list(APPEND queries "?runner")
  endif()
  foreach(query IN LISTS queries)
    set(name ${A_NAME})
    set(address ${page})
    if(query STREQUAL "?runner")
      string(APPEND name _runner)
      string(APPEND address ${query})
    endif()
    add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/browser/run_page.py
      ${options} ${address})
    set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    foreach(m IN LISTS A_MODULES)
      _vtr_build_target(${name} ${m})
    endforeach()
  endforeach()
endfunction()
