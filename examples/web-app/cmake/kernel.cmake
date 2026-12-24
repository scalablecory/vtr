# The arm64 kernel image on a board with a Cadence GEM (kernel.cpp, decision 0066):
# xlnx-zcu102 under QEMU, the GEM's PHY polled over MDIO, entropy from /chosen/rng-seed;
# and its twin, m1_sim_gem.
if(VTR_FREESTANDING AND VTR_PLATFORM STREQUAL "aarch64-kernel")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  set(kernel_app_deps aarch64-kernel ${web_app_deps} dhcp netstack cadence phy regs)
  vtr_kernel_image(NAME web_app_kernel SOURCES kernel.cpp DEPS ${kernel_app_deps})
  vtr_kernel_image(NAME web_app_kernel_test SOURCES kernel.cpp DEPS ${kernel_app_deps})
  target_compile_definitions(web_app_kernel_test PRIVATE VTR_WEB_APP_TEST_SERVICES)
  if(VTR_BUILD_TESTS)
    # DHCP, mDNS, HTTP, ping and a link flap through the QEMU monitor, as m1_uefi, on
    # xlnx-zcu102 (TCG: slower than KVM, hence the longer timeout).
    add_test(NAME m1_kernel_zcu102 COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      kernel $<TARGET_FILE_DIR:web_app_kernel_test>/web_app_kernel_test.img
      --machine xlnx-zcu102 --dtb ${VTR_DTB_zcu102})
    add_test(NAME m1_kernel_zcu102_shipped COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      kernel $<TARGET_FILE_DIR:web_app_kernel>/web_app_kernel.img --shipped
      --machine xlnx-zcu102 --dtb ${VTR_DTB_zcu102})
    # Idle, as m1_uefi_idle: one timer wakeup between two counter dumps (the dump) and 30
    # PHY polls, which the run loop makes (gem_link.hpp), not the timers.
    add_test(NAME m1_kernel_zcu102_idle COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      kernel $<TARGET_FILE_DIR:web_app_kernel>/web_app_kernel.img --idle
      --machine xlnx-zcu102 --dtb ${VTR_DTB_zcu102})
    set_tests_properties(m1_kernel_zcu102 m1_kernel_zcu102_shipped m1_kernel_zcu102_idle
      PROPERTIES LABELS "netns;m1;qemu;build-target:zcu102_dtb" TIMEOUT 300)
    _vtr_build_target(m1_kernel_zcu102 web_app_kernel_test)
    _vtr_build_target(m1_kernel_zcu102_shipped web_app_kernel)
    _vtr_build_target(m1_kernel_zcu102_idle web_app_kernel)
    # Pay-for-use: the GEM image carries the GEM and the clause 22 PHY driver, and none of
    # virtio, the Intel NICs, io_uring, storage, IPv6 or TLS.
    add_test(NAME m1_footprint_kernel COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_kernel>
      --forbid "vtr::virtio::" --forbid "vtr::e1000::" --forbid "vtr::uring::"
      --forbid "serve_bulk" --forbid "vtr::block::" --forbid "vtr::nvme::"
      --require "vtr::cadence::gem_device<" --require "vtr::phy::c22_phy<"
      --require "vtr::net::stack" --require "vtr::platform::" --require "stack::on_tcp"
      ${m1_forbid_ipv6} ${m1_forbid_tls})
    set_tests_properties(m1_footprint_kernel PROPERTIES
      LABELS "m1;footprint;build-target:web_app_kernel")
  endif()
elseif(NOT VTR_FREESTANDING)
  # The twin: the Cadence GEM driver over its register model, the PHY driver over the
  # model's PHY, and the image's link path (gem_link.hpp). No vouched row: the GEM vouches
  # for no checksum.
  vtr_test(NAME m1_sim_gem SOURCES ${m1_sim_common} sim/env.cpp sim/board_gem.cpp sim/gem.cpp
    ARGS "m1-sim fault matrix: clean link" LABELS "m1;sim"
    DEPS ${web_app_deps} dhcp netstack cadence phy simulation random TIMEOUT 120)
  if(TARGET m1_sim_gem)
    target_include_directories(m1_sim_gem PRIVATE ${VTR_ROOT}/hal/cadence/tests
      ${VTR_ROOT}/libraries/net/phy/tests)
    target_compile_definitions(m1_sim_gem PRIVATE VTR_WEB_APP_SIM_GEM)
    m1_sim_fault_rows(m1_sim_gem m1-sim 120 loss duplication corruption jitter "every fault")
    m1_sim_board(m1_sim_gem ${m1_board_shortages})
    add_test(NAME m1_sim_gem_phy_loss COMMAND m1_sim_gem "a PHY without power")
    m1_sim_props(m1_sim_gem_phy_loss "m1;sim" 60)
  endif()
endif()
