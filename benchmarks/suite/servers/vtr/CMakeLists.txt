# The shop of benchmarks/suite/contract.md on vtr's web framework, and its twin.
cmake_minimum_required(VERSION 3.28)
project(vtr-shop VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/vtr.cmake)

set(shop_deps web-server web-json json postgres memcached passwords crypto timebase random network
  executor coro sync async-io arena charconv time)
if(VTR_FREESTANDING)
  # The shop without an operating system, for a PC with an Intel network card (image.py).
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_uefi_image(NAME shop_uefi SOURCES image.cpp
    DEPS ${shop_deps} ${VTR_PLATFORM} e1000 net-config pools json)
  target_include_directories(shop_uefi PRIVATE ${VTR_ROOT}/examples/fridge)
  include(${CMAKE_CURRENT_LIST_DIR}/hyperv.cmake)
  if(VTR_BUILD_TESTS)
    add_test(NAME shop_image_qemu COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/shop_image_test.py
      $<TARGET_FILE_DIR:shop_uefi>/shop_uefi.img)
    set_tests_properties(shop_image_qemu PROPERTIES
      LABELS "qemu;build-target:shop_uefi" TIMEOUT 200)
  endif()
  return()
endif()
vtr_example(NAME shop SOURCES main.cpp DEPS ${shop_deps} net-system)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET shop)
  # The shop whose rings count what they ask for: only when somebody names it.
  vtr_example(NAME shop_counted SOURCES main.cpp counted_ring.cpp
    ${VTR_ROOT}/hal/linux/uring/src/ring.cpp DEPS ${shop_deps} net-system uring)
  target_compile_definitions(shop_counted PRIVATE VTR_URING_COUNTS)
  set_target_properties(shop_counted PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()
vtr_test(NAME shop_test SOURCES tests/shop_test.cpp
  DEPS ${shop_deps} web-client network-testing)
vtr_test(NAME tally_in_image_test SOURCES tests/tally_in_image_test.cpp
  DEPS web-json json executor coro sync async-io time network network-testing)
