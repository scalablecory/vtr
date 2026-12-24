cmake_minimum_required(VERSION 3.28)
project(vtr-malloc-shim VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME malloc-shim KIND hosted DEPS allocators-hosted gheap gheap-linux
  SOURCES src/malloc_shim.cpp)
target_link_libraries(vtr_malloc_shim PUBLIC ${CMAKE_DL_LIBS})
# A program that links it gets it, whether or not its own objects call malloc.
target_link_options(vtr_malloc_shim INTERFACE LINKER:--undefined=malloc)

# The same functions under other names, which every sanitizer can watch.
vtr_test(NAME malloc_shim_functions_test SOURCES tests/malloc_shim_functions_test.cpp
  DEPS allocators-hosted gheap gheap-linux)
if(TARGET malloc_shim_functions_test)
  target_include_directories(malloc_shim_functions_test PRIVATE include)
  target_link_libraries(malloc_shim_functions_test PRIVATE ${CMAKE_DL_LIBS})
endif()

# A sanitizer's runtime is the malloc of its programs.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize" AND NOT VTR_FREESTANDING)
  # For LD_PRELOAD. It brings the C++ runtime inside it: a C program gets no other library.
  # Only the C names leave it, and a thread's heap is found without __tls_get_addr, which may
  # itself call malloc.
  # check.py's gate finds the target by the file's name.
  add_library(vtr_malloc_shim_preload SHARED src/malloc_shim.cpp)
  set_target_properties(vtr_malloc_shim_preload PROPERTIES PREFIX "")
  target_include_directories(vtr_malloc_shim_preload PRIVATE include)
  target_compile_options(vtr_malloc_shim_preload PRIVATE -fvisibility=hidden
    -ftls-model=initial-exec)
  target_link_libraries(vtr_malloc_shim_preload PRIVATE vtr_gheap_linux vtr_warnings vtr_profile
    ${CMAKE_DL_LIBS})
  # A preset says where the compiler finds its linker in the flags of executables alone.
  separate_arguments(linker_flags NATIVE_COMMAND "${CMAKE_EXE_LINKER_FLAGS}")
  target_link_options(vtr_malloc_shim_preload PRIVATE ${linker_flags} -static-libstdc++ -static-libgcc
    LINKER:--exclude-libs=ALL LINKER:-Bsymbolic LINKER:-z,nodelete
    LINKER:-z,defs)

  vtr_test(NAME malloc_shim_test SOURCES tests/malloc_shim_test.cpp DEPS malloc-shim)
  vtr_benchmark(NAME malloc_shim_bench SOURCES benchmarks/malloc_shim_bench.cpp DEPS malloc-shim)
  # The notebook of the guide, which has a bug: linked with the shim, for its footprint, and
  # without it, which the driver runs with and without the preloaded library.
  vtr_example(NAME malloc_shim_example SOURCES examples/malloc_shim_example.cpp DEPS malloc-shim
    FOOTPRINT malloc-shim)
  vtr_example(NAME malloc_shim_notebook SOURCES examples/malloc_shim_example.cpp
    OUTPUT examples/malloc_shim_example.out DRIVER examples/malloc_shim_example.py)
  if(TEST malloc_shim_notebook_runs)
    _vtr_build_target(malloc_shim_notebook_runs vtr_malloc_shim_preload)
  endif()

  # Real programs over the preloaded library: what is installed, and tests of this tree that
  # use many threads, coroutines or irregular sizes. An emulated program's loader is not ours.
  if(VTR_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
    set(binaries "")
    set(labels build-target:vtr_malloc_shim_preload)
    foreach(t coro_test executor_test gheap_system_test http_pipeline_test http_test json_fields_test)
      if(TARGET ${t})
        list(APPEND labels build-target:${t})
        list(APPEND binaries $<TARGET_FILE:${t}>)
      endif()
    endforeach()
    add_test(NAME malloc_shim_programs COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/real_programs.py
      $<TARGET_FILE:vtr_malloc_shim_preload> ${binaries})
    set_tests_properties(malloc_shim_programs PROPERTIES TIMEOUT 240 LABELS "${labels}")
  endif()
endif()
