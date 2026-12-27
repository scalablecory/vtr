# The plant pot of desk-board's usage guide as images: for a PC with an Intel network card, whose
# board is the fridge's, and for a virtual machine of Hyper-V. The program is in
# hal/linux/desk-board.
if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_uefi_image(NAME plant_pot_uefi
    SOURCES ${VTR_ROOT}/hal/linux/desk-board/examples/plant_pot_image.cpp
    DEPS ${VTR_PLATFORM} e1000 executor network net-config pools web-server)
  target_include_directories(plant_pot_uefi PRIVATE ${VTR_ROOT}/examples/fridge)
  if(VTR_BUILD_TESTS)
    add_test(NAME plant_pot_qemu COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/plant_pot_qemu_test.py
      $<TARGET_FILE_DIR:plant_pot_uefi>/plant_pot_uefi.img --arch ${VTR_UEFI_ARCH}
      --expect "pot.local waits for a network" "serving on http://10.0.2.15:80/"
      "serving on http://pot.local/")
    set_tests_properties(plant_pot_qemu PROPERTIES
      LABELS "netns;qemu;build-target:plant_pot_uefi" TIMEOUT 200)
  endif()
endif()
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
  vtr_uefi_image(NAME plant_pot_hyperv_uefi
    SOURCES ${VTR_ROOT}/hal/linux/desk-board/examples/plant_pot_hyperv.cpp
    DEPS ${VTR_PLATFORM} hyperv-board network net-config web-server)
  if(VTR_BUILD_TESTS)
    # QEMU has Hyper-V's bus without a network adapter; a real host has both.
    vtr_qemu_test(NAME plant_pot_hyperv_qemu IMAGE plant_pot_hyperv_uefi TIMEOUT 60
      ARGS --cpu host,hv-vpindex,hv-time,hv-synic,hv-stimer --device vmbus-bridge
        --monitor --input-after "waits for a network" --input "\\x01cquit\\n"
        --expect-status 0
      EXPECT "no network: the host offers no network adapter. Add one in Hyper-V Manager: Settings, Add Hardware, Network Adapter"
        "pot.local waits for a network")
    vtr_qemu_test(NAME plant_pot_other_card_qemu IMAGE plant_pot_uefi TIMEOUT 60
      ARGS --device e1000,romfile= --expect-status 35
      EXPECT "this program needs the network card 8086:10d3"
        "this PC has the network card 8086:100e" "this machine has no network card of this kind")
  endif()
endif()
