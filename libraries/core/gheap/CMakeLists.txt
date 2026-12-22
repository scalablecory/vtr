cmake_minimum_required(VERSION 3.28)
project(vtr-gheap VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME gheap KIND portable HEADER_ONLY DEPS core allocators)
vtr_test(NAME gheap_page_test SOURCES tests/gheap_page_test.cpp DEPS gheap)
vtr_example(NAME gheap_example SOURCES examples/gheap_example.cpp DEPS gheap RUN FOOTPRINT gheap)
vtr_benchmark(NAME gheap_bench SOURCES benchmarks/gheap_bench.cpp DEPS gheap)

# Decision 0205 item 8: a single-core page has no atomic instruction, no remote list and no
# owner check, and no_hardening no key (tests/gheap_page_probe.cpp). At -O2 on every preset,
# so the sizes compared are optimized code's; and on the no-OS ones too, where a single-core
# build's own default page is among those held to no atomics. Not on RV32, whose atomic
# instructions the tool does not know, nor under a sanitizer, whose checks are the code.
if(VTR_BUILD_TESTS AND NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "riscv32"
   AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  add_library(gheap_page_probe OBJECT tests/gheap_page_probe.cpp)
  target_compile_options(gheap_page_probe PRIVATE -O2)
  target_link_libraries(gheap_page_probe PRIVATE vtr_gheap vtr_warnings vtr_profile)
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
