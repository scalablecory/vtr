cmake_minimum_required(VERSION 3.28)
project(vtr-gheap VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME gheap KIND portable HEADER_ONLY DEPS core allocators random)
vtr_test(NAME gheap_page_test SOURCES tests/gheap_page_test.cpp DEPS gheap)
vtr_test(NAME gheap_heap_test SOURCES tests/gheap_heap_test.cpp DEPS gheap)
vtr_test(NAME gheap_store_test SOURCES tests/gheap_store_test.cpp DEPS gheap)
vtr_test(NAME gheap_retention_test SOURCES tests/gheap_retention_test.cpp DEPS gheap)
vtr_test(NAME gheap_hardening_test SOURCES tests/gheap_hardening_test.cpp DEPS gheap)
vtr_test(NAME gheap_remote_test SOURCES tests/gheap_remote_test.cpp DEPS gheap)
vtr_test(NAME gheap_system_test SOURCES tests/gheap_system_test.cpp DEPS gheap)
vtr_test(NAME gheap_pages_test SOURCES tests/gheap_pages_test.cpp DEPS gheap)
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  vtr_test(NAME gheap_reentry_test SOURCES tests/gheap_reentry_test.cpp DEPS gheap)
endif()
vtr_test(NAME gheap_fuzz_check_test SOURCES tests/gheap_fuzz_check_test.cpp DEPS gheap)
vtr_fuzz(NAME gheap_fuzz SOURCES fuzz/gheap_fuzz.cpp DEPS gheap
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
# Every interleaving of small scenarios, each step a fiber switch: optimized in every preset.
vtr_test(NAME gheap_model_test SOURCES tests/gheap_model_test.cpp DEPS gheap)
if(TARGET gheap_model_test)
  target_compile_options(gheap_model_test PRIVATE -O2)
endif()
# The guide's examples run on Linux's ready-made heap where a reader would; Windows' has its
# own (gheap-windows).
if(NOT WIN32)
vtr_example(NAME gheap_example SOURCES examples/gheap_example.cpp DEPS gheap gheap-linux
  DRIVER examples/gheap_example.py OUTPUT examples/gheap_example.out FOOTPRINT gheap)
vtr_example(NAME gheap_cache SOURCES examples/gheap_cache.cpp DEPS gheap gheap-linux
  OUTPUT examples/gheap_cache.out)
vtr_example(NAME gheap_threads SOURCES examples/gheap_threads.cpp DEPS gheap gheap-linux
  OUTPUT examples/gheap_threads.out)
vtr_example(NAME gheap_system SOURCES examples/gheap_system.cpp DEPS gheap random-linux
  OUTPUT examples/gheap_system.out)
# It shows glibc's own answers too, which a sanitizer's malloc replaces.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  vtr_example(NAME gheap_misuse SOURCES examples/gheap_misuse.cpp DEPS gheap gheap-linux
    DRIVER examples/gheap_misuse.py OUTPUT examples/gheap_misuse.out)
endif()
vtr_example(NAME gheap_note_test SOURCES examples/gheap_note_test.cpp
  DEPS gheap gheap-linux simulation OUTPUT examples/gheap_note_test.out)
endif()
vtr_benchmark(NAME gheap_bench SOURCES benchmarks/gheap_bench.cpp DEPS gheap)

# Decision 0205 item 8: a single-core page or heap has no atomic instruction, no remote list
# and no owner check, and no_hardening no key and no map lookup on a free
# (tests/gheap_page_probe.cpp, tests/gheap_heap_probe.cpp). At -O2 on every preset, so the
# sizes compared are optimized code's; and on the no-OS ones too, where a single-core build's
# own default page is among those held to no atomics. Not under a sanitizer, whose checks are
# the code.
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  foreach(part page heap)
    add_library(gheap_${part}_probe OBJECT tests/gheap_${part}_probe.cpp)
    target_compile_options(gheap_${part}_probe PRIVATE -O2)
    target_link_libraries(gheap_${part}_probe PRIVATE vtr_gheap vtr_warnings vtr_profile)
  endforeach()
  add_test(NAME gheap_heap_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_OBJECTS:gheap_heap_probe>
    --atomics-only-in "^probe_shared_" --atomics-only-in "vtr::alloc::concurrent"
    # Hosted, <vtr/allocators/pool.hpp> alone puts the default pool's exit hook in every object.
    --atomics-only-in "^vtr::alloc::config_.*::thread_exit::"
    --no-larger "^probe_local_free$" "^probe_reference_free$"
    --no-larger "^probe_local_allocate$" "^probe_reference_allocate$"
    --no-larger "^size_local_heap$" "^size_reference_heap$"
    --no-larger "^size_local_segment$" "^size_reference_segment$")
  set_tests_properties(gheap_heap_footprint PROPERTIES
    LABELS "footprint;build-target:gheap_heap_probe" TIMEOUT 60)
  add_test(NAME gheap_page_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_OBJECTS:gheap_page_probe>
    --atomics-only-in "^probe_shared_" --atomics-only-in "block_page<vtr::alloc::concurrent"
    --no-larger "^probe_local_free$" "^probe_reference_free$"
    --no-larger "^probe_local_allocate$" "^probe_reference_allocate$"
    --no-larger "^size_local_plain$" "^size_reference_plain$"
    --no-larger "^size_local_keyed$" "^size_reference_keyed$"
    --no-larger "^size_shared_plain$" "^size_reference_shared$")
  set_tests_properties(gheap_page_footprint PROPERTIES
    LABELS "footprint;build-target:gheap_page_probe" TIMEOUT 60)
endif()
