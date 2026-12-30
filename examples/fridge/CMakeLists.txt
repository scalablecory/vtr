# A fridge that reports its temperature (decision 0261): one program on Linux, on Windows, on a
# PC without an operating system and on networks that exist only in a test.
if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  set(deps ${VTR_PLATFORM} e1000 executor network net-config pools)
  vtr_uefi_image(NAME fridge_uefi SOURCES image.cpp DEPS ${deps} web-client)
  # The one that finds by itself where to report.
  vtr_uefi_image(NAME fridge_home_uefi SOURCES home_image.cpp DEPS ${deps} web-client neighbors)
  # net::machine's contract on the same board: libraries/ cannot name a platform.
  vtr_uefi_image(NAME fridge_network_contract_uefi SOURCES tests/network_contract.cpp DEPS ${deps})
  if(VTR_BUILD_TESTS)
    # What a report takes, on net::machine and on its parts put together by hand.
    vtr_uefi_image(NAME fridge_cost_machine_uefi SOURCES tests/cost_machine.cpp
      DEPS ${deps} web-client)
    vtr_uefi_image(NAME fridge_cost_by_hand_uefi SOURCES tests/cost_by_hand.cpp
      DEPS ${deps} web-client netstack)
    function(fridge_qemu_test name image)
      add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/fridge_qemu_test.py
        $<TARGET_FILE_DIR:${image}>/${image}.img --arch ${VTR_UEFI_ARCH} ${ARGN})
      set_tests_properties(${name} PROPERTIES
        LABELS "netns;qemu;build-target:${image}" TIMEOUT 200)
    endfunction()
    fridge_qemu_test(fridge_qemu fridge_uefi --only moment)
    fridge_qemu_test(fridge_cable_qemu fridge_uefi --only cable)
    fridge_qemu_test(fridge_server_qemu fridge_uefi --only server)
    add_test(NAME fridge_home_qemu COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/fridge_home_qemu_test.py
      $<TARGET_FILE_DIR:fridge_home_uefi>/fridge_home_uefi.img --arch ${VTR_UEFI_ARCH})
    set_tests_properties(fridge_home_qemu PROPERTIES
      LABELS "netns;qemu;build-target:fridge_home_uefi" TIMEOUT 200)
    # What a search of the network costs: its functions in the image that has one, within 200 bytes
    # of what they take, and none in the one that has not. A change that needs more says why.
    # report_to_hub names the browser in its type, and is the program's own with its web::client.
    set(search "vtr::mdns::|service_book|service_browser|stack_ears|browsers_port|mdns_port")
    set(search "^(?!.*report_to_hub).*(${search})")
    set(search_bytes_x86_64 48800)
    set(search_bytes_aarch64 46800)
    add_test(NAME fridge_home_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:fridge_home_uefi>
      --require "browse_table.*::heard" --require "service_book.*::arrange"
      --max-text "${search}=${search_bytes_${VTR_UEFI_ARCH}}")
    add_test(NAME fridge_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:fridge_uefi>
      --require "web::client" --forbid "${search}" --forbid "vtr::ip::igmp"
      # It sends a text: what a web::client needs for a body in pieces is not there.
      --require "web::detail::exchange.*::send_text"
      --forbid "::send_pieces|::reach_in_time|::skip_within|write_lease")
    set_tests_properties(fridge_home_footprint PROPERTIES
      LABELS "footprint;build-target:fridge_home_uefi" TIMEOUT 60)
    set_tests_properties(fridge_footprint PROPERTIES
      LABELS "footprint;build-target:fridge_uefi" TIMEOUT 60)
    fridge_qemu_test(fridge_cost_qemu fridge_cost_machine_uefi --cost 240)
    fridge_qemu_test(fridge_cost_by_hand_qemu fridge_cost_by_hand_uefi --cost 240)
    vtr_qemu_test(NAME fridge_network_contract_qemu IMAGE fridge_network_contract_uefi TIMEOUT 90
      ARGS --more-netdev user,id=n1 --device e1000e,netdev=n1,romfile=
      EXPECT "network contract: 11 cases hold, addresses given back: yes")
  endif()
endif()
vtr_example(NAME fridge SOURCES linux.cpp DEPS net-system web-client ASKS_NAMES)
vtr_test(NAME fridge_test SOURCES tests/fridge_test.cpp
  DEPS web-client net-config net-config-testing network-testing neighbors TIMEOUT 60)
