# The clipboard of hyperv-board's usage guide as an image for Hyper-V. The program, its page and
# their tests are in hal/hyperv-board.
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_uefi_image(NAME clipboard_uefi
    SOURCES image.cpp ${VTR_ROOT}/hal/hyperv-board/examples/clipboard_image.cpp
    DEPS ${VTR_PLATFORM} hyperv-board network web-server web-json)
  if(VTR_BUILD_TESTS)
    # QEMU has Hyper-V's bus without a network adapter; a real host has both.
    vtr_qemu_test(NAME clipboard_qemu IMAGE clipboard_uefi TIMEOUT 60
      ARGS --cpu host,hv-vpindex,hv-time,hv-synic,hv-stimer --device vmbus-bridge
        --monitor --input-after "waits for a network" --input "\\x01cquit\\n" --expect-status 0
      EXPECT "clip.local waits for a network")
    vtr_qemu_test(NAME clipboard_elsewhere_qemu IMAGE clipboard_uefi TIMEOUT 60
      ARGS --cpu host --expect-status 35 EXPECT "not running on Hyper-V .no Hv#1 interface.")
  endif()
endif()
