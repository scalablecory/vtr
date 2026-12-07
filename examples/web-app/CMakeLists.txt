# The M1 web application: one app source (app.hpp), three composition roots.
if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_uefi_image(NAME web_app_uefi SOURCES uefi.cpp
    DEPS x86_64-uefi http mdns dhcp netstack virtio telemetry executor pools pci)
  if(VTR_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME m1_uefi COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      uefi $<TARGET_FILE_DIR:web_app_uefi>/web_app_uefi.img)
    set_tests_properties(m1_uefi PROPERTIES LABELS "netns;m1;qemu" TIMEOUT 180)
    # M1 footprint gate: the bootable image carries no io_uring code.
    add_test(NAME m1_footprint_uefi COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:web_app_uefi> --forbid "vtr::uring::" --forbid "io_uring"
      --forbid "format_http_date" --forbid "response_stream" --forbid "body_reader"
      --require "vtr::virtio::" --require "vtr::net::stack" --require "vtr::platform::")
    set_tests_properties(m1_footprint_uefi PROPERTIES LABELS "m1;footprint")
  endif()
else()
  vtr_example(NAME web_app_linux SOURCES linux_sockets.cpp DEPS http mdns uring executor telemetry pools random-linux)
  vtr_example(NAME web_app_tap SOURCES linux_tap.cpp
    DEPS http mdns dhcp netstack uring executor telemetry pools random-linux)
  if(TARGET web_app_linux AND VTR_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME m1_linux_sockets COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      linux-sockets $<TARGET_FILE:web_app_linux>)
    add_test(NAME m1_linux_tap COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      linux-tap $<TARGET_FILE:web_app_tap>)
    set_tests_properties(m1_linux_sockets m1_linux_tap PROPERTIES LABELS "netns;m1" TIMEOUT 120)
    # M1 footprint gate: the Linux sockets build carries no native stack, driver, DHCP or
    # platform code; the TAP build carries no virtio or platform code.
    add_test(NAME m1_footprint_linux COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:web_app_linux> --forbid "vtr::net::" --forbid "vtr::tcp::" --forbid "vtr::ip::"
      --forbid "vtr::ethernet::" --forbid "vtr::dhcp::" --forbid "vtr::virtio::" --forbid "vtr::platform::"
      --require "vtr::uring::" --require "vtr::mdns::" --require "vtr::http::")
    add_test(NAME m1_footprint_tap COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:web_app_tap> --forbid "vtr::virtio::" --forbid "vtr::platform::"
      --forbid "response_stream" --forbid "body_reader"
      --require "vtr::net::stack" --require "vtr::dhcp::" --require "vtr::uring::")
    set_tests_properties(m1_footprint_linux m1_footprint_tap PROPERTIES LABELS "m1;footprint")
  endif()
endif()
