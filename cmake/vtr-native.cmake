# Helpers for bootable x86-64 UEFI images (freestanding profile only).
include_guard(GLOBAL)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# vtr_uefi_image(NAME n SOURCES ... DEPS ...)
# Produces <n>.elf, <n>.efi and <n>.img (FAT ESP with EFI/BOOT/BOOTX64.EFI).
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
    -Wl,-T,${VTR_ROOT}/platforms/x86_64-uefi/linker.ld -Wl,--no-dynamic-linker
    -Wl,-z,notext -Wl,--gc-sections -Wl,-Map,$<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.map
    -Wl,--pack-dyn-relocs=none)
  target_compile_options(${A_NAME} PRIVATE -ffunction-sections -fdata-sections)
  add_custom_command(TARGET ${A_NAME} POST_BUILD
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/image-builder/elf2efi.py
            $<TARGET_FILE:${A_NAME}> $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.efi
    COMMAND ${VTR_ROOT}/tools/image-builder/mkesp.sh
            $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.efi $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.img
    VERBATIM)
endfunction()

# vtr_qemu_test(NAME t IMAGE target [EXPECT regex...] [ARGS runner args...])
function(vtr_qemu_test)
  cmake_parse_arguments(A "" "NAME;IMAGE;TIMEOUT" "EXPECT;ARGS" ${ARGN})
  set(expect_args "")
  foreach(e IN LISTS A_EXPECT)
    list(APPEND expect_args --expect "${e}")
  endforeach()
  add_test(NAME ${A_NAME}
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/test-runner/qemu_run.py
            --image $<TARGET_FILE_DIR:${A_IMAGE}>/${A_IMAGE}.img ${expect_args} ${A_ARGS})
  if(NOT A_TIMEOUT)
    set(A_TIMEOUT 120)
  endif()
  set_tests_properties(${A_NAME} PROPERTIES TIMEOUT ${A_TIMEOUT} LABELS qemu)
endfunction()
