# The app on the Intel NICs QEMU's q35 has (decision 0060): one UEFI image per NIC, chosen
# at compile time, each holding its own driver alone (uefi.cpp on the UEFI web host, the
# host's NIC parameter e1000e_nic or igb_nic, x86-64 only); and their twins, the same
# scenarios on the e1000 driver over its register model.
if(VTR_FREESTANDING AND VTR_UEFI_ARCH STREQUAL "x86_64")
  include(${VTR_ROOT}/cmake/vtr-app.cmake)
  set(m1_intel_nics e1000e igb)
  foreach(nic IN LISTS m1_intel_nics)
    string(TOUPPER ${nic} nic_upper)
    vtr_app_uefi(NAME web_app_uefi_${nic} SOURCES uefi.cpp NIC ${nic} DEPS ${web_app_deps})
    vtr_app_uefi(NAME web_app_uefi_${nic}_test SOURCES uefi.cpp NIC ${nic} DEPS ${web_app_deps})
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
      _vtr_build_target(m1_uefi_${nic} web_app_uefi_${nic}_test)
      _vtr_build_target(m1_uefi_${nic}_shipped web_app_uefi_${nic})
    endforeach()
    # Strict pay-for-use across NICs: each image runs on the UEFI web host (its
    # uefi_host:: code), carries its own driver and neither the other chip nor virtio-net;
    # the test image too, which serves the bulk services (virtio-net's segmentation pool is
    # not built for it).
    foreach(nic IN LISTS m1_intel_nics)
      if(nic STREQUAL "e1000e")
        set(other_chip igb_chip)
      else()
        set(other_chip e1000e_chip)
      endif()
      add_test(NAME m1_footprint_uefi_${nic} COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_uefi_${nic}>
        --forbid "vtr::virtio::" --forbid "${other_chip}" --forbid "vtr::uring::"
        --forbid "serve_bulk" --forbid "vtr::block::"
        --require "${nic}_chip" --require "vtr::net::stack" --require "vtr::platform::"
        --require "uefi_host::" ${m1_forbid_ipv6} ${m1_forbid_tls})
      add_test(NAME m1_footprint_uefi_${nic}_test COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_uefi_${nic}_test>
        --forbid "vtr::virtio::" --forbid "${other_chip}" --forbid "tso_pool"
        --require "${nic}_chip" --require "serve_bulk" --require "uefi_host::" ${m1_forbid_tls})
      set_tests_properties(m1_footprint_uefi_${nic} m1_footprint_uefi_${nic}_test PROPERTIES
        LABELS "m1;footprint")
      _vtr_build_target(m1_footprint_uefi_${nic} web_app_uefi_${nic})
      _vtr_build_target(m1_footprint_uefi_${nic}_test web_app_uefi_${nic}_test)
    endforeach()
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
