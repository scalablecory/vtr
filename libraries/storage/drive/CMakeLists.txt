cmake_minimum_required(VERSION 3.28)
project(vtr-drive VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# A medium with its volume, for any file system (decision 0245). Header-only. `fat` and `exfat`
# depend on it for their drive.hpp; only the tests here depend on them.
vtr_library(NAME drive KIND portable HEADER_ONLY
  DEPS core allocators buffer charconv coro async-io partition timebase)
# Each test is built for FAT, and once more for exFAT (tests/kit.hpp).
vtr_test(NAME drive_test SOURCES tests/drive_test.cpp tests/drive_open_test.cpp
  DEPS drive block fat)
vtr_test(NAME drive_open_exfat_test SOURCES tests/drive_open_test.cpp DEPS drive block exfat)
vtr_test(NAME drive_files_test SOURCES tests/drive_files_test.cpp DEPS drive block fat)
vtr_test(NAME drive_files_exfat_test SOURCES tests/drive_files_test.cpp DEPS drive block exfat)
vtr_test(NAME drive_flush_test SOURCES tests/drive_flush_test.cpp DEPS drive block fat)
vtr_test(NAME drive_flush_exfat_test SOURCES tests/drive_flush_test.cpp DEPS drive block exfat)
vtr_test(NAME drive_tree_test SOURCES tests/drive_tree_test.cpp DEPS drive block fat)
vtr_test(NAME drive_tree_exfat_test SOURCES tests/drive_tree_test.cpp DEPS drive block exfat)
vtr_test(NAME drive_guests_test SOURCES tests/drive_guests_test.cpp DEPS drive block fat)
vtr_test(NAME drive_guests_exfat_test SOURCES tests/drive_guests_test.cpp DEPS drive block exfat)
vtr_test(NAME drive_erase_test SOURCES tests/drive_erase_test.cpp DEPS drive block fat SHARDS 4)
vtr_test(NAME drive_erase_exfat_test SOURCES tests/drive_erase_test.cpp DEPS drive block exfat
  SHARDS 4)
vtr_test(NAME drive_theirs_test SOURCES tests/drive_theirs_test.cpp DEPS drive block fat)
vtr_test(NAME drive_theirs_exfat_test SOURCES tests/drive_theirs_test.cpp DEPS drive block exfat)
vtr_test(NAME drive_sweep_test SOURCES tests/drive_sweep_test.cpp DEPS drive block fat)
vtr_test(NAME drive_sweep_exfat_test SOURCES tests/drive_sweep_test.cpp DEPS drive block exfat)
vtr_test(NAME drive_unreadable_test SOURCES tests/drive_unreadable_test.cpp DEPS drive block fat)
vtr_test(NAME drive_unreadable_exfat_test SOURCES tests/drive_unreadable_test.cpp
  DEPS drive block exfat)
vtr_test(NAME drive_copies_test SOURCES tests/drive_copies_test.cpp DEPS drive block fat)
vtr_test(NAME drive_copies_exfat_test SOURCES tests/drive_copies_test.cpp DEPS drive block exfat)
vtr_test(NAME drive_bad_days_test SOURCES tests/drive_bad_days_test.cpp
  DEPS drive block fat simulation)
vtr_test(NAME drive_bad_days_exfat_test SOURCES tests/drive_bad_days_test.cpp
  DEPS drive block exfat simulation)
vtr_test(NAME drive_rescue_test SOURCES tests/drive_rescue_test.cpp
  DEPS drive block fat simulation)
vtr_test(NAME drive_rescue_exfat_test SOURCES tests/drive_rescue_test.cpp
  DEPS drive block exfat simulation)
vtr_test(NAME drive_changed_test SOURCES tests/drive_changed_test.cpp
  DEPS drive block fat executor simulation)
vtr_test(NAME drive_changed_exfat_test SOURCES tests/drive_changed_test.cpp
  DEPS drive block exfat executor simulation)
# The order of its cases makes the four parts of like length.
vtr_test(NAME drive_step_test SOURCES tests/drive_step_test.cpp DEPS drive block fat REFUSES_NTH
  SHARDS 4)
vtr_test(NAME drive_step_exfat_test SOURCES tests/drive_step_test.cpp DEPS drive block exfat
  REFUSES_NTH SHARDS 4)
vtr_test(NAME drive_refused_test SOURCES tests/drive_refused_test.cpp
  DEPS drive block fat allocators)
vtr_test(NAME drive_refused_exfat_test SOURCES tests/drive_refused_test.cpp
  DEPS drive block exfat allocators)
foreach(test drive_refused_test drive_refused_exfat_test)
  if(TARGET ${test})
    # It brings a page source of its own, in place of the build's (refused_frames.hpp).
    set_target_properties(${test} PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
    target_compile_definitions(${test} PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
  endif()
endforeach()
foreach(test drive_open_exfat_test drive_files_exfat_test drive_tree_exfat_test
        drive_guests_exfat_test drive_erase_exfat_test drive_theirs_exfat_test
        drive_sweep_exfat_test drive_changed_exfat_test drive_step_exfat_test
        drive_refused_exfat_test drive_unreadable_exfat_test drive_copies_exfat_test
        drive_bad_days_exfat_test drive_flush_exfat_test drive_rescue_exfat_test)
  if(TARGET ${test})
    target_compile_definitions(${test} PRIVATE DRIVE_TESTS_EXFAT)
  endif()
endforeach()
# Devices that a drive does not take: tests/drive_unusable.cpp. `changed()` is refused in its body,
# which only a compiler that makes code gets to: no -fsyntax-only.
if(VTR_COMPILE_TESTS AND TARGET drive_changed_test)
  set(drive_unusable_flags ${CMAKE_CURRENT_BINARY_DIR}/drive_unusable.flags)
  file(GENERATE OUTPUT ${drive_unusable_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:drive_changed_test,INCLUDE_DIRECTORIES>,\n-I>\n")
  # Never built, and not to be removed: it puts the file in the compile database, where clang-tidy
  # reads its flags. Without it clang-tidy takes those of the file with the most similar name.
  add_library(drive_unusable_flags OBJECT EXCLUDE_FROM_ALL tests/drive_unusable.cpp)
  target_link_libraries(drive_unusable_flags PRIVATE vtr_drive vtr_block vtr_fat vtr_executor)
  target_compile_definitions(drive_unusable_flags PRIVATE VTR_CASE=0)
  set(drive_unusable_1 "a drive has to know how this device finds a card that was put in")
  set(drive_unusable_2 "this device cannot tell that a card was put in")
  foreach(n RANGE 3)
    add_test(NAME drive_unusable_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -S -o /dev/null
      -DVTR_CASE=${n} @${drive_unusable_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/drive_unusable.cpp)
    set_tests_properties(drive_unusable_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/drive_unusable.cpp")
    if(DEFINED drive_unusable_${n})
      set_tests_properties(drive_unusable_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "${drive_unusable_${n}}")
    endif()
  endforeach()
endif()
# The coroutine frames in drive_step_test and drive_step_exfat_test, as linux-gcc and
# linux-clang build them, against tests/frames.json. Mirrored in
# libraries/storage/fat/CMakeLists.txt: change both.
set(drive_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(drive_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(drive_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND drive_frames_key AND TARGET drive_step_test)
  add_test(NAME drive_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py
    check ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:drive_step_test>
    ${drive_frames_key})
  set_tests_properties(drive_frames PROPERTIES LABELS "build-target:drive_step_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
  add_test(NAME drive_exfat_frames COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/frames/frames.py check ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json
    $<TARGET_FILE:drive_step_exfat_test> ${drive_frames_key}-exfat)
  set_tests_properties(drive_exfat_frames PROPERTIES
    LABELS "build-target:drive_step_exfat_test" TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
# Strict pay-for-use: a program that only reads files has none of the code that writes them. Not
# under a sanitizer, whose names are others.
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  add_library(drive_reads_probe OBJECT tests/drive_reads_probe.cpp)
  target_link_libraries(drive_reads_probe
    PRIVATE vtr_drive vtr_block vtr_fat vtr_exfat vtr_warnings vtr_profile)
  add_test(NAME drive_reads_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_OBJECTS:drive_reads_probe>
    --forbid "basic_drive<.*>::(repair_volume|settle|change|mount_again|begin_held|end)[(<]"
    --forbid "volume<.*>::(open|create|create_entry|truncate|mkdir|remove|rename|allocate)[(]"
    --forbid "volume<.*>::(write|write_bytes|free_chain|delete_entry|delete_set)[(]"
    --require "basic_drive<.*>::holds[(]")
  set_tests_properties(drive_reads_footprint PROPERTIES
    LABELS "footprint;build-target:drive_reads_probe" TIMEOUT 60)
endif()
# The README's table of sizes (tests/sizes.json): tools/footprint/size_table.py drive.
vtr_size_programs(NAME drive_size SOURCE tests/drive_size_programs.cpp PARTS 0 1 2 3 4 5 6 7 8
  DEPS drive block fat)
vtr_example(NAME drive_first SOURCES examples/drive_first.cpp DEPS drive block fat exfat executor
  OUTPUT examples/drive_first.out)
vtr_example(NAME drive_days SOURCES examples/drive_days.cpp DEPS drive block fat executor
  OUTPUT examples/drive_days.out)
vtr_example(NAME drive_choose SOURCES examples/drive_choose.cpp DEPS drive block fat executor
  OUTPUT examples/drive_choose.out)
vtr_example(NAME drive_erase SOURCES examples/drive_erase.cpp DEPS drive block fat partition executor
  OUTPUT examples/drive_erase.out)
vtr_benchmark(NAME drive_bench SOURCES benchmarks/drive_bench.cpp DEPS drive block fat executor
  COUNTS benchmarks/counts.json)
vtr_fuzz(NAME drive_fuzz SOURCES fuzz/drive_fuzz.cpp DEPS drive block fat executor
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME drive_exfat_fuzz SOURCES fuzz/drive_exfat_fuzz.cpp DEPS drive block exfat executor
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/drive_exfat_fuzz_corpus)
