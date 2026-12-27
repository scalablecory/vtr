# Helpers for bootable images (freestanding profiles only): UEFI on x86-64 and AArch64,
# a bare ELF on the constrained profiles (Cortex-M, RV32).
include_guard(GLOBAL)
# A cache variable: the include guard runs this once, and every directory needs the value.
# It is also qemu_run.py's --arch.
if(VTR_FREESTANDING_PROFILE STREQUAL "aarch64-kernel")
  set(VTR_UEFI_ARCH aarch64-kernel CACHE INTERNAL "")
elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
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

# Every image carries a build id (decision 0107 item 10): the linker writes the GNU note
# (--build-id), each linker script keeps it in read-only data between __build_id_start
# and __build_id_end, and tools/symbolize/symbolize.py matches a log to its ELF by it.
# Each image kind below links with -Wl,--build-id=sha1.

# Every image gets the post-link unwind check (decision 0096 item 1): each function has
# an unwind entry, but for the stubs tools/footprint/unwind_exempt.json lists and the
# toolchain's libgcc helpers on the microcontroller profiles. Test <n>_unwind_tables,
# beside the footprint gates.
function(_vtr_unwind_check name)
  if(VTR_BUILD_TESTS)
    set(runtime "")
    if(VTR_LIBGCC)
      set(runtime --runtime ${VTR_LIBGCC})
    endif()
    add_test(NAME ${name}_unwind_tables COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/unwind_check.py $<TARGET_FILE:${name}> ${runtime})
    set_tests_properties(${name}_unwind_tables PROPERTIES
      LABELS "footprint;build-target:${name}")
  endif()
endfunction()

# The targets an image links: its DEPS, then the in-tree C++ runtime every image needs
# (decision 0096 item 2): every translation unit is built with exceptions and RTTI, so
# landing pads name the personality routine and `noexcept` frames its terminate path.
function(_vtr_image_deps out)
  set(deps "")
  foreach(d IN LISTS ARGN ITEMS unwind cxxabi)
    vtr_require(${d})
    vtr_target_name(${d} dt)
    if(NOT dt IN_LIST deps)
      list(APPEND deps ${dt})
    endif()
  endforeach()
  set(${out} ${deps} PARENT_SCOPE)
endfunction()

# A crash's trace goes on through the interrupt into the function that failed and its
# callers (decision 0257 item 15): the option links platforms/uefi-common/src/trace.cpp and
# the interrupt entry's unwind table. SHORT_CRASH_TRACE: an image without them, whose crash
# prints the failing instruction's address and no callers.
set(VTR_CRASH_CALLERS -Wl,-u,vtr_crash_callers CACHE INTERNAL "")

# Every 64-bit image names the frames of its panics and traces itself (decision 0107 item
# 10): the option links platforms/uefi-common/src/frame_names.cpp, which refers to
# `__trace_names`, so the image's build appends its name table (elf2efi.py, kernel_names.py).
# NO_TRACE_NAMES: an image without them, whose frames are addresses for symbolize.py.
set(VTR_TRACE_NAMES -Wl,-u,vtr_frame_name CACHE INTERNAL "")

# vtr_uefi_image(NAME n SOURCES ... DEPS ... [APP_SOURCES ...] [FILES ...] [NOT_BUILT]
#                [SHORT_CRASH_TRACE] [NO_TRACE_NAMES])
# Produces <n>.elf, <n>.efi and <n>.img (FAT ESP with EFI/BOOT/BOOTX64.EFI, or
# BOOTAA64.EFI on AArch64). FILES go into the root directory of <n>.img, for a program that
# reads them through the firmware. NOT_BUILT: left out of the build (EXCLUDE_FROM_ALL) and of
# the unwind check, for an image whose test is its link error. APP_SOURCES, the
# application's own among the SOURCES: an image with a name table (decision 0107 item 10)
# classes its functions by them, and its build fails when it cannot (trace_names.py). Every
# image has that table unless it says NO_TRACE_NAMES (VTR_TRACE_NAMES above).
function(vtr_uefi_image)
  cmake_parse_arguments(A "NOT_BUILT;SHORT_CRASH_TRACE;NO_TRACE_NAMES" "NAME"
    "SOURCES;DEPS;APP_SOURCES;FILES" ${ARGN})
  set(files "")
  foreach(f IN LISTS A_FILES)
    get_filename_component(f ${f} ABSOLUTE)
    list(APPEND files ${f})
  endforeach()
  set(app_sources "")
  if(A_APP_SOURCES)
    set(app_sources --source-root ${VTR_ROOT} --app-sources)
    foreach(s IN LISTS A_APP_SOURCES)
      get_filename_component(s ${s} ABSOLUTE)
      list(APPEND app_sources ${s})
    endforeach()
  endif()
  _vtr_image_deps(deps ${A_DEPS})
  add_executable(${A_NAME} ${A_SOURCES})
  # elf2efi.py and trace_names.py run after the link: a change to either relinks too.
  set_target_properties(${A_NAME} PROPERTIES SUFFIX ".elf" LINK_DEPENDS
    "${VTR_ROOT}/tools/image-builder/uefi.ld;${VTR_ROOT}/tools/image-builder/elf2efi.py;${VTR_ROOT}/tools/image-builder/trace_names.py")
  if(files) # they are copied after the link too
    set_property(TARGET ${A_NAME} APPEND PROPERTY LINK_DEPENDS ${files})
  endif()
  target_link_libraries(${A_NAME} PRIVATE ${deps} vtr_warnings vtr_profile)
  target_link_options(${A_NAME} PRIVATE
    -Wl,-T,${VTR_ROOT}/tools/image-builder/uefi.ld -Wl,--no-dynamic-linker
    -Wl,-z,notext -Wl,--gc-sections -Wl,-Map,$<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.map
    -Wl,--pack-dyn-relocs=none -Wl,--build-id=sha1
    # The debug information of a function --gc-sections dropped gets the address -1, not 0:
    # at 0 its range would cover the image's first functions (the text starts at 0x1000),
    # and a symbolizer would name them from the dropped function's file.
    "-Wl,-z,dead-reloc-in-nonalloc=.debug_*=0xffffffffffffffff")
  if(NOT A_SHORT_CRASH_TRACE)
    target_link_options(${A_NAME} PRIVATE ${VTR_CRASH_CALLERS})
  endif()
  if(NOT A_NO_TRACE_NAMES)
    target_link_options(${A_NAME} PRIVATE ${VTR_TRACE_NAMES})
  endif()
  target_compile_options(${A_NAME} PRIVATE -ffunction-sections -fdata-sections)
  add_custom_command(TARGET ${A_NAME} POST_BUILD
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/image-builder/elf2efi.py
            $<TARGET_FILE:${A_NAME}> $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.efi ${app_sources}
            $<$<BOOL:$<TARGET_PROPERTY:${A_NAME},VTR_TRACE_LINES>>:--lines> # vtr_throw_trace's
    COMMAND ${VTR_ROOT}/tools/image-builder/mkesp.sh
            $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.efi $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.img
            ${VTR_UEFI_ARCH} ${files}
    VERBATIM COMMAND_EXPAND_LISTS)
  if(A_NOT_BUILT)
    set_target_properties(${A_NAME} PROPERTIES EXCLUDE_FROM_ALL TRUE)
  else()
    _vtr_unwind_check(${A_NAME})
  endif()
endfunction()

# vtr_mcu_image(NAME n SOURCES ... DEPS ...)
# Produces <n>.elf for a microcontroller platform, linked with the script the platform
# names in VTR_MCU_LINKER_SCRIPT, or in LINKER_SCRIPT for an image of another board
# (libgcc is the toolchain's, last on the line), and <n>.map.
function(vtr_mcu_image)
  cmake_parse_arguments(A "" "NAME;LINKER_SCRIPT" "SOURCES;DEPS" ${ARGN})
  if(NOT A_LINKER_SCRIPT)
    set(A_LINKER_SCRIPT ${VTR_MCU_LINKER_SCRIPT})
  endif()
  _vtr_image_deps(deps ${A_DEPS})
  add_executable(${A_NAME} ${A_SOURCES})
  set_target_properties(${A_NAME} PROPERTIES SUFFIX ".elf")
  target_link_libraries(${A_NAME} PRIVATE ${deps} vtr_warnings vtr_profile)
  target_link_options(${A_NAME} PRIVATE -T ${A_LINKER_SCRIPT} -Wl,--gc-sections
    -Wl,-Map,$<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.map -Wl,--build-id=sha1)
  set_target_properties(${A_NAME} PROPERTIES LINK_DEPENDS ${A_LINKER_SCRIPT})
  _vtr_unwind_check(${A_NAME})
endfunction()

# vtr_kernel_image(NAME n SOURCES ... DEPS ... [NO_TRACE_NAMES])
# Produces <n>.elf (a static PIE linked at 0 with the platform's VTR_KERNEL_LINKER_SCRIPT)
# and <n>.img, the raw arm64 Image a firmware or QEMU's -kernel loads (decision 0050), with
# the image's name table after its last page (kernel_names.py) unless NO_TRACE_NAMES.
function(vtr_kernel_image)
  cmake_parse_arguments(A "NO_TRACE_NAMES" "NAME" "SOURCES;DEPS" ${ARGN})
  _vtr_image_deps(deps ${A_DEPS})
  add_executable(${A_NAME} ${A_SOURCES})
  set_target_properties(${A_NAME} PROPERTIES SUFFIX ".elf" LINK_DEPENDS
    "${VTR_KERNEL_LINKER_SCRIPT};${VTR_ROOT}/tools/image-builder/kernel_names.py;${VTR_ROOT}/tools/image-builder/trace_names.py")
  target_link_libraries(${A_NAME} PRIVATE ${deps} vtr_warnings vtr_profile)
  target_link_options(${A_NAME} PRIVATE
    -Wl,-T,${VTR_KERNEL_LINKER_SCRIPT} -Wl,--no-dynamic-linker
    -Wl,-z,notext -Wl,--gc-sections -Wl,-Map,$<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.map
    -Wl,--pack-dyn-relocs=none -Wl,--build-id=sha1 ${VTR_CRASH_CALLERS})
  if(NOT A_NO_TRACE_NAMES)
    target_link_options(${A_NAME} PRIVATE ${VTR_TRACE_NAMES})
  endif()
  target_compile_options(${A_NAME} PRIVATE -ffunction-sections -fdata-sections)
  add_custom_command(TARGET ${A_NAME} POST_BUILD
    COMMAND /usr/bin/llvm-objcopy-20 -O binary $<TARGET_FILE:${A_NAME}>
            $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.img
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/image-builder/kernel_names.py
            $<TARGET_FILE:${A_NAME}> $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.img
    VERBATIM)
  _vtr_unwind_check(${A_NAME})
endfunction()

# vtr_dtb(NAME n SOURCE file.dts [SET /path:prop=value ...]): <n>.dtb in the build tree,
# compiled by dts2dtb.py (the development machine has no dtc), as target <n>_dtb; its
# path in VTR_DTB_<n>. SET makes a variant (string properties replaced).
function(vtr_dtb)
  cmake_parse_arguments(A "" "NAME;SOURCE" "SET" ${ARGN})
  set(out ${CMAKE_CURRENT_BINARY_DIR}/${A_NAME}.dtb)
  set(sets "")
  foreach(s IN LISTS A_SET)
    list(APPEND sets --set ${s})
  endforeach()
  add_custom_command(OUTPUT ${out}
    COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/image-builder/dts2dtb.py ${sets} ${A_SOURCE} ${out}
    DEPENDS ${A_SOURCE} ${VTR_ROOT}/tools/image-builder/dts2dtb.py VERBATIM)
  add_custom_target(${A_NAME}_dtb ALL DEPENDS ${out})
  set(VTR_DTB_${A_NAME} ${out} CACHE INTERNAL "")
endfunction()

# vtr_image(...): the platform's image kind (vtr_mcu_image on a microcontroller, a kernel
# image on the aarch64-kernel profile, else UEFI).
function(vtr_image)
  if(VTR_MCU_IMAGES)
    vtr_mcu_image(${ARGN})
  elseif(VTR_UEFI_ARCH STREQUAL "aarch64-kernel")
    vtr_kernel_image(${ARGN})
  else()
    vtr_uefi_image(${ARGN})
  endif()
endfunction()

# vtr_qemu_test(NAME t IMAGE target [EXPECT regex...] [SYMBOLIZED regex...]
#               [ARGS runner args...])
# SYMBOLIZED: the run's output goes through tools/symbolize/symbolize.py with the image's
# ELF, and each regex must match the named output (a panic's frames named by function).
function(vtr_qemu_test)
  cmake_parse_arguments(A "" "NAME;IMAGE;TIMEOUT" "EXPECT;ARGS;SYMBOLIZED" ${ARGN})
  set(expect_args "")
  foreach(e IN LISTS A_EXPECT)
    list(APPEND expect_args --expect "${e}")
  endforeach()
  if(NOT A_TIMEOUT)
    set(A_TIMEOUT 120)
  endif()
  # AArch64 runs under TCG: the firmware alone takes about 6 s on a quiet machine and
  # several times that when other guests share it, so its timeouts are three times longer.
  if(VTR_UEFI_ARCH MATCHES "^aarch64")
    math(EXPR A_TIMEOUT "${A_TIMEOUT} * 3")
  endif()
  # A kernel image boots on the board the test names (ARGS --machine M --dtb D); without
  # one, on the platform's default board (VTR_KERNEL_DEFAULT_ARGS).
  set(default_board OFF)
  if(VTR_UEFI_ARCH STREQUAL "aarch64-kernel" AND NOT "--machine" IN_LIST A_ARGS)
    list(PREPEND A_ARGS ${VTR_KERNEL_DEFAULT_ARGS})
    set(default_board ON)
  endif()
  # The runner stops the guest a little before ctest would kill the runner.
  math(EXPR guest_timeout "${A_TIMEOUT} - 5")
  # A microcontroller boots the ELF itself (no firmware, no ESP).
  set(image $<TARGET_FILE_DIR:${A_IMAGE}>/${A_IMAGE}.img)
  if(VTR_MCU_IMAGES)
    set(image $<TARGET_FILE:${A_IMAGE}>)
  endif()
  set(symbolize "")
  if(A_SYMBOLIZED)
    set(symbolize ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/symbolize/symbolize.py
      $<TARGET_FILE:${A_IMAGE}>)
    foreach(e IN LISTS A_SYMBOLIZED)
      list(APPEND symbolize --expect "${e}")
    endforeach()
    list(APPEND symbolize --)
  endif()
  add_test(NAME ${A_NAME}
    COMMAND ${symbolize} ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/test-runner/qemu_run.py
            --arch ${VTR_UEFI_ARCH} --timeout ${guest_timeout}
            --image ${image} ${expect_args} ${A_ARGS})
  # What the run reads from the build tree (tools/check.py builds these, not the whole
  # tree): the image, and the device tree that ARGS names (vtr_dtb's <n>.dtb is target
  # <n>_dtb's) or the default board's.
  set(labels qemu build-target:${A_IMAGE})
  if(default_board)
    set(dtb_targets ${VTR_KERNEL_DEFAULT_TARGETS})
  else()
    set(dtb_targets "")
    foreach(arg IN LISTS A_ARGS)
      string(REGEX MATCH "([^/]*)[.]dtb$" dtb "${arg}")
      if(dtb)
        list(APPEND dtb_targets ${CMAKE_MATCH_1}_dtb)
      endif()
    endforeach()
  endif()
  foreach(t IN LISTS dtb_targets)
    list(APPEND labels build-target:${t})
  endforeach()
  set_tests_properties(${A_NAME} PROPERTIES TIMEOUT ${A_TIMEOUT} LABELS "${labels}")
endfunction()
