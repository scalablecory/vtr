cmake_minimum_required(VERSION 3.28)
project(vtr-rpi-3b VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The Raspberry Pi 3 Model B board composition (phase 13b): the M1 web application
# (examples/web-app/rpi.cpp) on the aarch64-kernel platform, its network a CDC-ECM
# function behind the USB hub on the BCM2837's DWC2 root port (the board's LAN9514 hub;
# QEMU has no LAN9514, so a usb-hub with usb-net on its first port stands in on raspi3b).
if(VTR_FREESTANDING AND VTR_FREESTANDING_PROFILE STREQUAL "aarch64-kernel")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_require(aarch64-kernel)
  set(app ${VTR_ROOT}/examples/web-app)
  include_directories(${VTR_ROOT}/platforms/web-host/common/include) # app.hpp's bulk services
  # The SD card (sdhci, sd) is read at boot (examples/web-app/rpi_sd.hpp).
  set(deps aarch64-kernel http mdns web dhcp netstack dwc2 usb telemetry executor pools sdhci
    sd)
  vtr_kernel_image(NAME web_app_rpi_3b SOURCES ${app}/rpi.cpp DEPS ${deps})
  vtr_kernel_image(NAME web_app_rpi_3b_test SOURCES ${app}/rpi.cpp DEPS ${deps})
  target_compile_definitions(web_app_rpi_3b PRIVATE VTR_WEB_APP_BOARD_RPI_3B)
  target_compile_definitions(web_app_rpi_3b_test PRIVATE VTR_WEB_APP_BOARD_RPI_3B
    VTR_WEB_APP_TEST_SERVICES)
  # The board's own Ethernet (the LAN9514's function on the hub's port 1, hal/lan95xx)
  # instead of CDC-ECM. QEMU has no LAN95xx: footprint-gated and twin-tested
  # (m1_sim_rpi_3b_lan), not booted.
  vtr_kernel_image(NAME web_app_rpi_3b_lan SOURCES ${app}/rpi.cpp DEPS ${deps} lan95xx)
  target_compile_definitions(web_app_rpi_3b_lan PRIVATE VTR_WEB_APP_BOARD_RPI_3B
    VTR_WEB_APP_NIC_LAN95XX)
  # The time a USB frame takes there and back through the hub, in the guest.
  vtr_kernel_image(NAME rpi_3b_bench SOURCES ${VTR_ROOT}/platforms/aarch64-kernel/demo/usb_demo.cpp
    DEPS aarch64-kernel dwc2 usb pools)
  target_compile_definitions(rpi_3b_bench PRIVATE VTR_USB_DEMO_BENCH VTR_USB_DEMO_HUB)

  set(raspi3b --machine raspi3b --dtb ${VTR_DTB_raspi3b})
  set(hub --device usb-hub,port=1)
  # With no hub on the root port the image powers the USB domain through the firmware,
  # waits for a connect (root_connect_limit), says so and stops. First the board the
  # firmware reports is checked against the composition's (phase 13f).
  vtr_qemu_test(NAME rpi_3b_no_function_qemu IMAGE web_app_rpi_3b TIMEOUT 60
    ARGS ${raspi3b} --expect-status 35
    EXPECT "board: revision 0xa02082, Raspberry Pi 3 Model B: the board it was built for"
    "usb: power domain on" "usb: no CDC-ECM function")
  # A hub with nothing on it: every port is tried, none has a function.
  vtr_qemu_test(NAME rpi_3b_empty_hub_qemu IMAGE web_app_rpi_3b TIMEOUT 60
    ARGS ${raspi3b} ${hub} --expect-status 35
    EXPECT "usb: hub 0409:55aa, 8 ports" "usb: no CDC-ECM function")
  # The board's SD card (decision 0080): the Arasan SDHCI, the card identified and raised to
  # high speed (250 MHz / 6 is the clock nearest below 50 MHz), blocks read and checked
  # against the pattern of a 4 MiB card, a write read back; without a card, the
  # image says so and stops.
  vtr_kernel_image(NAME rpi_3b_sd SOURCES ${VTR_ROOT}/platforms/aarch64-kernel/demo/sd_demo.cpp
    DEPS aarch64-kernel sdhci sd pools)
  vtr_qemu_test(NAME rpi_3b_sd_qemu IMAGE rpi_3b_sd TIMEOUT 120
    ARGS ${raspi3b} --sd-pattern 4
    EXPECT "sd: SDSC v2 card .*, 8192 blocks, .*, 4-bit bus at 41666666 Hz" "sd: blocks read and checked: 337"
    "sd: write and read-back of 2 blocks ok" "sd demo ok")
  vtr_qemu_test(NAME rpi_3b_no_card_qemu IMAGE rpi_3b_sd TIMEOUT 60
    ARGS ${raspi3b} --expect-status 35 EXPECT "sd: no card")
  # The same card on SDHOST, the chip's other SD controller: for a board whose Arasan
  # controller serves the Wi-Fi chip.
  vtr_kernel_image(NAME rpi_3b_sdhost
    SOURCES ${VTR_ROOT}/platforms/aarch64-kernel/demo/sd_demo.cpp
    DEPS aarch64-kernel bcm2835 sd pools)
  target_compile_definitions(rpi_3b_sdhost PRIVATE VTR_SD_SDHOST)
  vtr_qemu_test(NAME rpi_3b_sdhost_qemu IMAGE rpi_3b_sdhost TIMEOUT 120
    ARGS ${raspi3b} --sd-pattern 4
    EXPECT "sd: SDHOST at " "sd: SDSC v2 card .*, 8192 blocks"
    "sd: blocks read and checked: 337" "sd: write and read-back of 2 blocks ok" "sd demo ok")
  vtr_qemu_test(NAME rpi_3b_bench_qemu IMAGE rpi_3b_bench TIMEOUT 120
    ARGS ${raspi3b} ${hub} --netdev user,id=n0 --device usb-net,netdev=n0,port=1.1
    EXPECT "usb: hub 0409:55aa, 8 ports" "usb bench: [0-9]+ ARP exchanges, mean [0-9]+ us"
    "usb demo ok")
  if(VTR_BUILD_TESTS)
    # The other boards' drivers are absent (no GEM, virtio or Intel NIC); the hub driver,
    # the USB host, ECM and the stack are there.
    add_test(NAME rpi_3b_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_rpi_3b>
      --forbid "vtr::virtio::" --forbid "vtr::e1000::" --forbid "vtr::cadence::gem"
      --forbid "serve_bulk" --forbid "vtr::tls::" --forbid "vtr::lan95xx::"
      --forbid "vtr::sdhci::adma2_engine<"
      --require "hub_device<" --require "vtr::dwc2::host<" --require "ecm_device<"
      --require "vtr::sd::card<" --require "vtr::sdhci::host<"
      --require "vtr::net::stack" --require "vtr::platform::")
    # The LAN9514 build: the LAN95xx driver behind the hub, kept up by the USB supervisor,
    # and no CDC-ECM (device or function finder) and no other board's NIC.
    add_test(NAME rpi_3b_lan_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_rpi_3b_lan>
      --forbid "vtr::virtio::" --forbid "vtr::e1000::" --forbid "vtr::cadence::gem"
      --forbid "serve_bulk" --forbid "vtr::tls::" --forbid "ecm_device<"
      --forbid "ecm_finder" --forbid "find_ecm"
      --require "vtr::usb::cdc::supervisor<vtr::lan95xx::device<"
      --require "vtr::lan95xx::device<" --require "hub_device<" --require "vtr::dwc2::host<"
      --require "vtr::sd::card<" --require "vtr::net::stack" --require "vtr::platform::")
    set_tests_properties(rpi_3b_footprint rpi_3b_lan_footprint PROPERTIES
      LABELS "m1;footprint")
    _vtr_build_target(rpi_3b_footprint web_app_rpi_3b)
    _vtr_build_target(rpi_3b_lan_footprint web_app_rpi_3b_lan)
    # DHCP, mDNS, HTTP and ping over usb-net behind a usb-hub, on a tap in a namespace.
    add_test(NAME m1_rpi_3b COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/examples/web-app/tests/m1_test.py kernel
      $<TARGET_FILE_DIR:web_app_rpi_3b_test>/web_app_rpi_3b_test.img
      --board 3b --dtb ${VTR_DTB_raspi3b})
    add_test(NAME m1_rpi_3b_shipped COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/examples/web-app/tests/m1_test.py kernel
      $<TARGET_FILE_DIR:web_app_rpi_3b>/web_app_rpi_3b.img --shipped
      --board 3b --dtb ${VTR_DTB_raspi3b})
    set_tests_properties(m1_rpi_3b m1_rpi_3b_shipped PROPERTIES
      LABELS "netns;m1;qemu;build-target:raspi3b_dtb" TIMEOUT 240)
    _vtr_build_target(m1_rpi_3b web_app_rpi_3b_test)
    _vtr_build_target(m1_rpi_3b_shipped web_app_rpi_3b)
  endif()
elseif(NOT VTR_FREESTANDING)
  # The board's simulated twin, m1_sim_rpi_3b, is defined beside the other twins
  # (examples/web-app/CMakeLists.txt, sim/board_rpi.hpp).
  # The rpi_3b_sd and rpi_3b_sdhost images' twin: their checks (demo/sd_check.hpp) over each
  # controller's register model and the SD card model.
  vtr_test(NAME rpi_3b_sd_sim SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/sim_sd.cpp LABELS "sim"
    DEPS sdhci bcm2835 sd executor simulation pools)
  if(TARGET rpi_3b_sd_sim)
    target_include_directories(rpi_3b_sd_sim PRIVATE ${VTR_ROOT}/hal/sdhci/tests
      ${VTR_ROOT}/platforms/aarch64-kernel/demo)
  endif()
endif()
