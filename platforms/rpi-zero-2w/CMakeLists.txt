cmake_minimum_required(VERSION 3.28)
project(vtr-rpi-zero-2w VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The Raspberry Pi Zero 2 W board composition (phase 13b): the M1 web application
# (examples/web-app/rpi.cpp) on the aarch64-kernel platform, its network a CDC-ECM
# function on the BCM2837's DWC2 OTG port as a host, with no hub. On QEMU's raspi3b (the
# same SoC); usb-net is put on the root port itself (port=1: QEMU otherwise chains a hub
# in front of the bus's last port).
if(VTR_FREESTANDING AND VTR_FREESTANDING_PROFILE STREQUAL "aarch64-kernel")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_require(aarch64-kernel)
  set(app ${VTR_ROOT}/examples/web-app)
  set(deps aarch64-kernel http mdns dhcp netstack dwc2 usb telemetry executor pools)
  vtr_kernel_image(NAME web_app_rpi_zero_2w SOURCES ${app}/rpi.cpp DEPS ${deps})
  vtr_kernel_image(NAME web_app_rpi_zero_2w_test SOURCES ${app}/rpi.cpp DEPS ${deps})
  target_compile_definitions(web_app_rpi_zero_2w PRIVATE VTR_WEB_APP_BOARD_RPI_ZERO_2W)
  target_compile_definitions(web_app_rpi_zero_2w_test PRIVATE VTR_WEB_APP_BOARD_RPI_ZERO_2W
    VTR_WEB_APP_TEST_SERVICES)
  # The time a USB frame takes there and back (ARP to QEMU's user network) in the guest.
  vtr_kernel_image(NAME rpi_zero_2w_bench SOURCES ${VTR_ROOT}/platforms/aarch64-kernel/demo/usb_demo.cpp
    DEPS aarch64-kernel dwc2 usb pools)
  target_compile_definitions(rpi_zero_2w_bench PRIVATE VTR_USB_DEMO_BENCH)

  set(raspi3b --machine raspi3b --dtb ${VTR_DTB_raspi3b})
  # With no USB function the image powers the USB domain through the firmware, waits for
  # a connect (root_connect_limit), says so and stops (no hang waiting for a device).
  vtr_qemu_test(NAME rpi_zero_2w_no_function_qemu IMAGE web_app_rpi_zero_2w TIMEOUT 60
    ARGS ${raspi3b} --expect-status 35 EXPECT "usb: power domain on" "usb: no CDC-ECM function")
  vtr_qemu_test(NAME rpi_zero_2w_bench_qemu IMAGE rpi_zero_2w_bench TIMEOUT 120
    ARGS ${raspi3b} --netdev user,id=n0 --device usb-net,netdev=n0,port=1
    EXPECT "usb bench: [0-9]+ ARP exchanges, mean [0-9]+ us" "usb demo ok")
  if(VTR_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    # The other boards' drivers are absent: no hub driver (the board has none), no GEM,
    # virtio or Intel NIC; the USB host, ECM and the stack are there.
    add_test(NAME rpi_zero_2w_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_rpi_zero_2w>
      --forbid "hub_device" --forbid "vtr::virtio::" --forbid "vtr::e1000::"
      --forbid "vtr::cadence::gem" --forbid "serve_bulk" --forbid "vtr::tls::"
      --require "vtr::dwc2::host<" --require "ecm_device<" --require "vtr::net::stack"
      --require "vtr::platform::")
    set_tests_properties(rpi_zero_2w_footprint PROPERTIES LABELS "m1;footprint")
    # DHCP, mDNS, HTTP and ping over usb-net on a tap in a network namespace.
    add_test(NAME m1_rpi_zero_2w COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/examples/web-app/tests/m1_test.py kernel
      $<TARGET_FILE_DIR:web_app_rpi_zero_2w_test>/web_app_rpi_zero_2w_test.img
      --board zero2w --dtb ${VTR_DTB_raspi3b})
    add_test(NAME m1_rpi_zero_2w_shipped COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/examples/web-app/tests/m1_test.py kernel
      $<TARGET_FILE_DIR:web_app_rpi_zero_2w>/web_app_rpi_zero_2w.img --shipped
      --board zero2w --dtb ${VTR_DTB_raspi3b})
    set_tests_properties(m1_rpi_zero_2w m1_rpi_zero_2w_shipped PROPERTIES
      LABELS "netns;m1;qemu" TIMEOUT 240)
  endif()
elseif(NOT VTR_FREESTANDING)
  # The simulated twin (examples/web-app/sim_rpi.cpp): the same app and USB path (DWC2
  # driver over its register model, CDC-ECM) over the simulator, the function on the root
  # port; the link fault matrix with a flap, USB bring-up, /stats.
  vtr_test(NAME m1_sim_rpi_zero_2w SOURCES ${VTR_ROOT}/examples/web-app/sim_rpi.cpp
    ARGS "fault matrix" LABELS "m1;sim" TIMEOUT 900
    DEPS http mdns dhcp netstack dwc2 usb executor simulation pools random telemetry)
  if(TARGET m1_sim_rpi_zero_2w)
    target_include_directories(m1_sim_rpi_zero_2w PRIVATE
      ${VTR_ROOT}/libraries/net/netstack/tests ${VTR_ROOT}/hal/dwc2/tests)
    target_compile_definitions(m1_sim_rpi_zero_2w PRIVATE VTR_WEB_APP_BOARD_RPI_ZERO_2W)
    add_test(NAME m1_sim_rpi_zero_2w_usb COMMAND m1_sim_rpi_zero_2w "USB bring-up")
    add_test(NAME m1_sim_rpi_zero_2w_stats COMMAND m1_sim_rpi_zero_2w "/stats")
    set_tests_properties(m1_sim_rpi_zero_2w_usb m1_sim_rpi_zero_2w_stats PROPERTIES
      LABELS "m1;sim" TIMEOUT 120)
  endif()
endif()
