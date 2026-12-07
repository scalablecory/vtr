cmake_minimum_required(VERSION 3.28)
project(vtr-platform-x86-64-uefi VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_uefi_image(NAME boot_smoke SOURCES smoke/boot_smoke.cpp)
  vtr_qemu_test(NAME boot_smoke_qemu IMAGE boot_smoke EXPECT "vtr boot smoke: hello" TIMEOUT 60)
endif()
