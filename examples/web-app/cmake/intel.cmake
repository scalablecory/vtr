# The app on the Intel NICs QEMU's q35 has (decision 0060): one UEFI image per NIC, chosen
# at compile time, each holding its own driver alone (uefi_intel.cpp, x86-64 only); and
# their twins, the same scenarios on the e1000 driver over its register model.
if(VTR_FREESTANDING AND VTR_UEFI_ARCH STREQUAL "x86_64")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  set(m1_intel_nics e1000e igb)
  foreach(nic IN LISTS m1_intel_nics)
    string(TOUPPER ${nic} nic_upper)
    set(nic_deps ${VTR_PLATFORM} ${web_app_deps} dhcp netstack e1000 regs pci)
    vtr_uefi_image(NAME web_app_uefi_${nic} SOURCES uefi_intel.cpp DEPS ${nic_deps})
    vtr_uefi_image(NAME web_app_uefi_${nic}_test SOURCES uefi_intel.cpp DEPS ${nic_deps})
    target_compile_definitions(web_app_uefi_${nic} PRIVATE VTR_WEB_APP_NIC_${nic_upper})
    target_compile_definitions(web_app_uefi_${nic}_test PRIVATE VTR_WEB_APP_NIC_${nic_upper}
      VTR_WEB_APP_TEST_SERVICES)
  endforeach()
  if(VTR_BUILD_TESTS)
    foreach(nic IN LISTS m1_intel_nics)
      # DHCP, mDNS, HTTP, ping and a link flap through the QEMU monitor, as m1_uefi.
      add_test(NAME m1_uefi_${nic} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
        uefi $<TARGET_FILE_DIR:web_app_uefi_${nic}_test>/web_app_uefi_${nic}_test.img
        --arch x86_64 --nic ${nic})
      add_test(NAME m1_uefi_${nic}_shipped COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
        uefi $<TARGET_FILE_DIR:web_app_uefi_${nic}>/web_app_uefi_${nic}.img --shipped
        --arch x86_64 --nic ${nic})
      set_tests_properties(m1_uefi_${nic} m1_uefi_${nic}_shipped PROPERTIES
        LABELS "netns;m1;qemu" TIMEOUT 240)
    endforeach()
    # Strict pay-for-use across NICs: each image carries its own driver and neither the
    # other chip nor virtio-net.
    add_test(NAME m1_footprint_uefi_e1000e COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_uefi_e1000e>
      --forbid "vtr::virtio::" --forbid "igb_chip" --forbid "vtr::uring::"
      --forbid "serve_bulk" --forbid "vtr::block::"
      --require "e1000e_chip" --require "vtr::net::stack" --require "vtr::platform::"
      ${m1_forbid_ipv6} ${m1_forbid_tls})
    add_test(NAME m1_footprint_uefi_igb COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_uefi_igb>
      --forbid "vtr::virtio::" --forbid "e1000e_chip" --forbid "vtr::uring::"
      --forbid "serve_bulk" --forbid "vtr::block::"
      --require "igb_chip" --require "vtr::net::stack" --require "vtr::platform::"
      ${m1_forbid_ipv6} ${m1_forbid_tls})
    set_tests_properties(m1_footprint_uefi_e1000e m1_footprint_uefi_igb PROPERTIES
      LABELS "m1;footprint")
  endif()
elseif(NOT VTR_FREESTANDING)
  foreach(nic e1000e igb)
    string(TOUPPER ${nic} nic_upper)
    vtr_test(NAME m1_sim_${nic} SOURCES ${m1_sim_sources} ARGS "m1-sim fault matrix: clean link"
      LABELS "m1;sim"
      DEPS ${web_app_deps} dhcp netstack e1000 simulation random TIMEOUT 120)
    if(TARGET m1_sim_${nic})
      target_include_directories(m1_sim_${nic} PRIVATE ${VTR_ROOT}/hal/e1000/tests)
      target_compile_definitions(m1_sim_${nic} PRIVATE VTR_WEB_APP_SIM_${nic_upper})
      m1_sim_fault_rows(m1_sim_${nic} m1-sim 120 ${m1_fault_rows})
      m1_sim_board(m1_sim_${nic} ${m1_board_shortages} "device receive")
    endif()
  endforeach()
endif()
