# Programs for a Raspberry Pi Pico 2 (decision 0276). platforms/rp2350-pico2 includes this file:
# a project says vtr_require(rp2350-pico2) and has the function.
include_guard(GLOBAL)
include(${CMAKE_CURRENT_LIST_DIR}/vtr-native.cmake)

# vtr_pico2_image(NAME n SOURCES ... [DEPS ...])
# Produces <n>.uf2, the file to copy onto the board's drive, and <n>.elf and <n>.map beside it.
# DEPS: the vtr components that the program uses besides pico2.
function(vtr_pico2_image)
  cmake_parse_arguments(A "" "NAME" "SOURCES;DEPS" ${ARGN})
  set(writer ${VTR_ROOT}/tools/image-builder/elf2uf2.py)
  vtr_mcu_image(NAME ${A_NAME} SOURCES ${A_SOURCES} DEPS rp2350-pico2 ${A_DEPS}
    LINKER_SCRIPT ${VTR_ROOT}/platforms/rp2350-pico2/link.ld)
  # The writer runs after the link: a change to it links again.
  set_property(TARGET ${A_NAME} APPEND PROPERTY LINK_DEPENDS ${writer})
  target_compile_options(${A_NAME} PRIVATE -ffunction-sections -fdata-sections)
  # The chip has no pages whose rights a segment's flags could set.
  target_link_options(${A_NAME} PRIVATE -Wl,--no-warn-rwx-segments)
  add_custom_command(TARGET ${A_NAME} POST_BUILD
    COMMAND ${Python3_EXECUTABLE} ${writer} $<TARGET_FILE:${A_NAME}>
            $<TARGET_FILE_DIR:${A_NAME}>/${A_NAME}.uf2 VERBATIM)
endfunction()
