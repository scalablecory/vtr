# Helpers for bootable images (freestanding profiles only): UEFI on x86-64 and AArch64,
# a bare ELF on the constrained profiles (Cortex-M, RV32).
include_guard(GLOBAL)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
# A cache variable: the include guard runs this once, and every directory needs the value.
# It is also qemu_run.py's --arch.
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
  set(VTR_UEFI_ARCH aarch64 CACHE INTERNAL "")
elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  set(VTR_UEFI_ARCH cortex-m CACHE INTERNAL "")
elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "riscv32")
  set(VTR_UEFI_ARCH riscv32 CACHE INTERNAL "")
else()
  set(VTR_UEFI_ARCH x86_64 CACHE INTERNAL "")
endif()
# Microcontroller profiles: a bare ELF that QEMU loads, no firmware and no ESP.
if(VTR_UEFI_ARCH MATCHES "^(cortex-m|riscv32)$")
  set(VTR_MCU_IMAGES ON CACHE INTERNAL "")
else()
  set(VTR_MCU_IMAGES OFF CACHE INTERNAL "")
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

# vtr_mcu_image(NAME n SOURCES ... DEPS ...)
# Produces <n>.elf for a microcontroller platform, linked with the script the platform
# names in VTR_MCU_LINKER_SCRIPT (libgcc is the toolchain's, last on the line), and
# <n>.map.
function(vtr_mcu_image)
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
  target_link_options(${A_NAME} PRIVATE -T ${VTR_MCU_LINKER_SCRIPT} -Wl,--gc-sections
    -Wl,-Map,$<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.map)
  set_target_properties(${A_NAME} PROPERTIES LINK_DEPENDS ${VTR_MCU_LINKER_SCRIPT})
endfunction()

# vtr_image(...): the platform's image kind (vtr_mcu_image on a microcontroller, else UEFI).
function(vtr_image)
  if(VTR_MCU_IMAGES)
    vtr_mcu_image(${ARGN})
  else()
    vtr_uefi_image(${ARGN})
  endif()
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
  # A microcontroller boots the ELF itself (no firmware, no ESP).
  set(image $<TARGET_FILE_DIR:${A_IMAGE}>/${A_IMAGE}.img)
  if(VTR_MCU_IMAGES)
    set(image $<TARGET_FILE:${A_IMAGE}>)
  endif()
  add_test(NAME ${A_NAME}
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/test-runner/qemu_run.py
            --arch ${VTR_UEFI_ARCH} --timeout ${guest_timeout}
            --image ${image} ${expect_args} ${A_ARGS})
  set_tests_properties(${A_NAME} PROPERTIES TIMEOUT ${A_TIMEOUT} LABELS qemu)
endfunction()
