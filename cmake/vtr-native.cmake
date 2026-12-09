# Helpers for bootable UEFI images, x86-64 and AArch64 (freestanding profiles only).
include_guard(GLOBAL)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
# A cache variable: the include guard runs this once, and every directory needs the value.
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
  set(VTR_UEFI_ARCH aarch64 CACHE INTERNAL "")
else()
  set(VTR_UEFI_ARCH x86_64 CACHE INTERNAL "")
endif()

# vtr_uefi_image(NAME n SOURCES ... DEPS ...)
# Produces <n>.elf, <n>.efi and <n>.img (FAT ESP with EFI/BOOT/BOOTX64.EFI, or
# BOOTAA64.EFI on AArch64).
function(vtr_uefi_image)
  cmake_parse_arguments(A "" "NAME" "SOURCES;DEPS" ${ARGN})
  set(deps "")
  foreach(d IN LISTS A_DEPS)
    vtr_require(${d})
    vtr_target_name(${d} dt)
    list(APPEND deps ${dt})
  endforeach()
  add_executable(${A_NAME} ${A_SOURCES})
  set_target_properties(${A_NAME} PROPERTIES SUFFIX ".elf")
  target_link_libraries(${A_NAME} PRIVATE ${deps} vtr_warnings vtr_profile)
  target_link_options(${A_NAME} PRIVATE
    -Wl,-T,${VTR_ROOT}/tools/image-builder/uefi.ld -Wl,--no-dynamic-linker
    -Wl,-z,notext -Wl,--gc-sections -Wl,-Map,$<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.map
    -Wl,--pack-dyn-relocs=none)
  target_compile_options(${A_NAME} PRIVATE -ffunction-sections -fdata-sections)
  add_custom_command(TARGET ${A_NAME} POST_BUILD
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/image-builder/elf2efi.py
            $<TARGET_FILE:${A_NAME}> $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.efi
    COMMAND ${VTR_ROOT}/tools/image-builder/mkesp.sh
            $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.efi $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.img
            ${VTR_UEFI_ARCH}
    VERBATIM)
endfunction()

# vtr_qemu_test(NAME t IMAGE target [EXPECT regex...] [ARGS runner args...])
function(vtr_qemu_test)
  cmake_parse_arguments(A "" "NAME;IMAGE;TIMEOUT" "EXPECT;ARGS" ${ARGN})
  set(expect_args "")
  foreach(e IN LISTS A_EXPECT)
    list(APPEND expect_args --expect "${e}")
  endforeach()
  if(NOT A_TIMEOUT)
    set(A_TIMEOUT 120)
  endif()
  # AArch64 runs under TCG: the firmware alone takes about 6 s on a quiet machine and
  # several times that when other guests share it, so its timeouts are three times longer.
  if(VTR_UEFI_ARCH STREQUAL "aarch64")
    math(EXPR A_TIMEOUT "${A_TIMEOUT} * 3")
  endif()
  # The runner stops the guest a little before ctest would kill the runner.
  math(EXPR guest_timeout "${A_TIMEOUT} - 5")
  add_test(NAME ${A_NAME}
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/test-runner/qemu_run.py
            --arch ${VTR_UEFI_ARCH} --timeout ${guest_timeout}
            --image $<TARGET_FILE_DIR:${A_IMAGE}>/${A_IMAGE}.img ${expect_args} ${A_ARGS})
  set_tests_properties(${A_NAME} PROPERTIES TIMEOUT ${A_TIMEOUT} LABELS qemu)
endfunction()
