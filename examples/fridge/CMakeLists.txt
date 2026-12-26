# A fridge that reports its temperature (decision 0261): one program on Linux, on Windows, on a
# PC without an operating system and on networks that exist only in a test.
if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  set(deps ${VTR_PLATFORM} e1000 executor network net-config pools)
  vtr_uefi_image(NAME fridge_uefi SOURCES image.cpp DEPS ${deps} web-client)
  # net::machine's contract on the same board: libraries/ cannot name a platform.
  vtr_uefi_image(NAME fridge_network_contract_uefi SOURCES tests/network_contract.cpp DEPS ${deps})
  if(VTR_BUILD_TESTS)
    add_test(NAME fridge_qemu COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/fridge_qemu_test.py
      $<TARGET_FILE_DIR:fridge_uefi>/fridge_uefi.img --arch ${VTR_UEFI_ARCH})
    set_tests_properties(fridge_qemu PROPERTIES
      LABELS "netns;qemu;build-target:fridge_uefi" TIMEOUT 300)
    vtr_qemu_test(NAME fridge_network_contract_qemu IMAGE fridge_network_contract_uefi TIMEOUT 90
      ARGS --more-netdev user,id=n1 --device e1000e,netdev=n1,romfile=
      EXPECT "network contract: 10 cases hold, addresses given back: yes")
  endif()
endif()
vtr_example(NAME fridge SOURCES linux.cpp DEPS net-system web-client ASKS_NAMES)
vtr_test(NAME fridge_test SOURCES tests/fridge_test.cpp
  DEPS web-client net-config net-config-testing network-testing TIMEOUT 60)
