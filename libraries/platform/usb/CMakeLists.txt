cmake_minimum_required(VERSION 3.28)
project(vtr-usb VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# USB host core (phase 13b, decision 0070): descriptors, the host-controller concept and
# its transfer queue, enumeration, and the CDC-ECM class driver. Header-only; the
# controllers are drivers (hal/dwc2).
vtr_library(NAME usb KIND portable HEADER_ONLY DEPS core buffer coro time async-io pools)
vtr_test(NAME usb_test SOURCES tests/usb_test.cpp tests/recovery_test.cpp
  tests/usb_hub_watch_test.cpp DEPS usb executor pools simulation)
vtr_test(NAME usb_pull_out_test SOURCES tests/usb_pull_out_test.cpp
  DEPS usb executor pools simulation)
vtr_test(NAME usb_hid_test SOURCES tests/hid_test.cpp DEPS usb executor pools simulation)
vtr_test(NAME usb_mass_storage_test SOURCES tests/usb_mass_storage_test.cpp DEPS usb executor simulation)
vtr_test(NAME usb_refused_test SOURCES tests/usb_refused_test.cpp
  DEPS usb executor pools simulation allocators)
vtr_test(NAME usb_shared_bus_test SOURCES tests/usb_shared_bus_test.cpp
  DEPS usb executor pools simulation allocators)
vtr_test(NAME usb_root_watch_test SOURCES tests/usb_root_watch_test.cpp
  DEPS usb executor pools simulation allocators)
vtr_test(NAME usb_sockets_test SOURCES tests/usb_sockets_test.cpp
  DEPS usb executor pools simulation allocators)
vtr_test(NAME usb_keyboards_test SOURCES tests/usb_keyboards_test.cpp
  DEPS usb executor pools simulation allocators)
vtr_test(NAME usb_any_keyboard_test SOURCES tests/usb_any_keyboard_test.cpp tests/any_bench.hpp
  DEPS usb executor pools simulation allocators)
vtr_test(NAME usb_any_scanner_test SOURCES tests/usb_any_scanner_test.cpp tests/any_bench.hpp
  DEPS usb executor pools simulation)
foreach(t usb_refused_test usb_shared_bus_test usb_root_watch_test usb_sockets_test
    usb_keyboards_test usb_any_keyboard_test)
  if(TARGET ${t})
    # It brings a page source of its own, in place of the build's, and the default pool has to
    # use that one under the sanitizers as well.
    set_target_properties(${t} PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
    target_compile_definitions(${t} PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
  endif()
endforeach()
# The drivers' coroutine frames, as linux-gcc and linux-clang build them, against
# tests/frames.json and tests/mass_storage_frames.json. Mirrored in
# libraries/storage/sd/CMakeLists.txt and hal/lan95xx/CMakeLists.txt: change all.
set(usb_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(usb_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(usb_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND usb_frames_key AND TARGET usb_test)
  add_test(NAME usb_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:usb_test> ${usb_frames_key})
  set_tests_properties(usb_frames PROPERTIES LABELS "build-target:usb_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
  add_test(NAME usb_mass_storage_frames COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/mass_storage_frames.json
    $<TARGET_FILE:usb_mass_storage_test> ${usb_frames_key})
  set_tests_properties(usb_mass_storage_frames PROPERTIES
    LABELS "build-target:usb_mass_storage_test" TIMEOUT 60 SKIP_RETURN_CODE 77)
  add_test(NAME usb_shared_bus_frames COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/shared_bus_frames.json
    $<TARGET_FILE:usb_shared_bus_test> ${usb_frames_key})
  set_tests_properties(usb_shared_bus_frames PROPERTIES
    LABELS "build-target:usb_shared_bus_test" TIMEOUT 60 SKIP_RETURN_CODE 77)
  add_test(NAME usb_root_watch_frames COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/root_watch_frames.json
    $<TARGET_FILE:usb_root_watch_test> ${usb_frames_key})
  set_tests_properties(usb_root_watch_frames PROPERTIES
    LABELS "build-target:usb_root_watch_test" TIMEOUT 60 SKIP_RETURN_CODE 77)
  add_test(NAME usb_sockets_frames COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/sockets_frames.json
    $<TARGET_FILE:usb_sockets_test> ${usb_frames_key})
  set_tests_properties(usb_sockets_frames PROPERTIES
    LABELS "build-target:usb_sockets_test" TIMEOUT 60 SKIP_RETURN_CODE 77)
  add_test(NAME usb_keyboards_frames COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/keyboards_frames.json
    $<TARGET_FILE:usb_keyboards_test> ${usb_frames_key})
  set_tests_properties(usb_keyboards_frames PROPERTIES
    LABELS "build-target:usb_keyboards_test" TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_fuzz(NAME usb_descriptor_fuzz SOURCES fuzz/descriptor_fuzz.cpp DEPS usb
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME usb_mass_storage_fuzz SOURCES fuzz/mass_storage_fuzz.cpp DEPS usb executor simulation
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/mass_storage_corpus)
vtr_benchmark(NAME usb_bench SOURCES benchmarks/usb_bench.cpp DEPS usb)
vtr_example(NAME usb_first SOURCES examples/usb_first.cpp examples/usb_meet.hpp
  DEPS usb executor simulation OUTPUT examples/usb_first.out FOOTPRINT usb)
vtr_example(NAME usb_typing SOURCES examples/usb_typing.cpp examples/usb_typing.hpp
  DEPS usb executor pools simulation OUTPUT examples/usb_typing.out)
vtr_example(NAME usb_scanner SOURCES examples/usb_scanner.cpp DEPS usb executor simulation
  OUTPUT examples/usb_scanner.out)
vtr_example(NAME usb_stick SOURCES examples/usb_stick.cpp DEPS usb executor simulation
  OUTPUT examples/usb_stick.out)
vtr_example(NAME usb_sockets SOURCES examples/usb_sockets.cpp examples/usb_sockets.hpp
  DEPS usb executor pools simulation OUTPUT examples/usb_sockets.out)
vtr_example(NAME usb_note SOURCES examples/usb_note.cpp examples/usb_note.hpp
  DEPS usb block executor fat pools simulation OUTPUT examples/usb_note.out)
# Booted by kernel_guides_note_qemu (platforms/aarch64-kernel).
vtr_example(NAME usb_note_pi SOURCES examples/usb_note_pi.cpp examples/usb_note.hpp
  DEPS usb executor fat pools raspberry-pi aarch64 BOARD aarch64)
# Booted by kernel_guides_raspi3b_qemu (platforms/aarch64-kernel).
vtr_example(NAME usb_pi SOURCES examples/usb_pi.cpp examples/usb_typing.hpp
  DEPS usb executor pools raspberry-pi aarch64 BOARD aarch64)
