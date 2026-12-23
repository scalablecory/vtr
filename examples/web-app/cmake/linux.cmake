# The Linux builds: kernel sockets on io_uring (linux_sockets.cpp) and the native stack on
# a TAP device (linux_tap.cpp); web_app_tap ships without the test services,
# web_app_tap_test has them. Their TLS builds are tls.cmake's.
if(VTR_FREESTANDING)
  return()
endif()
vtr_example(NAME web_app_linux SOURCES linux_sockets.cpp DEPS ${web_app_deps} uring random-linux)
set(tap_deps ${web_app_deps} dhcp netstack uring random-linux)
vtr_example(NAME web_app_tap SOURCES linux_tap.cpp DEPS ${tap_deps})
vtr_example(NAME web_app_tap_test SOURCES linux_tap.cpp DEPS ${tap_deps})
if(TARGET web_app_tap_test)
  target_compile_definitions(web_app_tap_test PRIVATE VTR_WEB_APP_TEST_SERVICES)
endif()
if(NOT (TARGET web_app_linux AND VTR_BUILD_TESTS))
  return()
endif()
# The run tests: not under qemu-user, which has no io_uring (VTR_URING_RUNS).
if(VTR_URING_RUNS)
  add_test(NAME m1_linux_sockets COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
    linux-sockets $<TARGET_FILE:web_app_linux>)
  add_test(NAME m1_linux_tap COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
    linux-tap $<TARGET_FILE:web_app_tap_test>)
  add_test(NAME m1_linux_tap_shipped COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
    linux-tap $<TARGET_FILE:web_app_tap> --shipped)
  set_tests_properties(m1_linux_sockets m1_linux_tap m1_linux_tap_shipped PROPERTIES
    LABELS "netns;m1" TIMEOUT 120)
  _vtr_build_target(m1_linux_sockets web_app_linux)
  _vtr_build_target(m1_linux_tap web_app_tap_test)
  _vtr_build_target(m1_linux_tap_shipped web_app_tap)
  add_test(NAME interop_linux_sockets COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py linux-sockets $<TARGET_FILE:web_app_linux>)
  add_test(NAME interop_linux_tap COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py linux-tap $<TARGET_FILE:web_app_tap_test>)
  # The impairment rows as their own tests, three each, so that each stays under a
  # minute.
  foreach(half 1 2)
    add_test(NAME interop_linux_tap_netem_${half} COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py linux-tap $<TARGET_FILE:web_app_tap_test>
      --netem-only ${half})
  endforeach()
  set_tests_properties(interop_linux_sockets interop_linux_tap interop_linux_tap_netem_1
    interop_linux_tap_netem_2 PROPERTIES
    LABELS "netns;m1;interop" TIMEOUT 600)
  _vtr_build_target(interop_linux_sockets web_app_linux)
  foreach(t interop_linux_tap interop_linux_tap_netem_1 interop_linux_tap_netem_2)
    _vtr_build_target(${t} web_app_tap_test)
  endforeach()
endif()
# M1 footprint gate: the Linux sockets build carries no native stack, driver, DHCP or
# platform code; the TAP build carries no virtio or platform code.
add_test(NAME m1_footprint_linux COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
  $<TARGET_FILE:web_app_linux> --forbid "vtr::net::" --forbid "vtr::tcp::" --forbid "vtr::ip::"
  --forbid "vtr::ethernet::" --forbid "vtr::dhcp::" --forbid "vtr::virtio::" --forbid "vtr::platform::"
  --forbid "spsc_ring" --forbid "mpsc_ring" --forbid "wake_flag" --forbid "uring::doorbell"
  --forbid "pipelined_client" --forbid "scripted_stream"
  --forbid "vtr::nvme::" --forbid "vtr::exfat::" --forbid "vtr::fat::" --forbid "block_file"
  --require "vtr::uring::" --require "vtr::mdns::" --require "vtr::http::" ${m1_forbid_tls})
add_test(NAME m1_footprint_tap COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
  $<TARGET_FILE:web_app_tap> --forbid "vtr::virtio::" --forbid "vtr::platform::"
  --forbid "response_stream" --forbid "body_reader" --forbid "serve_bulk" --forbid "bulk_session"
  --forbid "spsc_ring" --forbid "mpsc_ring" --forbid "wake_flag" --forbid "uring::doorbell"
  --forbid "vtr::nvme::" --forbid "vtr::exfat::" --forbid "vtr::fat::" --forbid "block_file"
  --require "vtr::net::stack" --require "vtr::dhcp::" --require "vtr::uring::"
  --require "stack::on_tcp" ${m1_forbid_ipv6} ${m1_forbid_tls})
add_test(NAME m1_footprint_tap_test COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
  $<TARGET_FILE:web_app_tap_test> --require "serve_bulk" ${m1_forbid_tls})
set_tests_properties(m1_footprint_linux m1_footprint_tap m1_footprint_tap_test PROPERTIES
  LABELS "m1;footprint")
_vtr_build_target(m1_footprint_linux web_app_linux)
_vtr_build_target(m1_footprint_tap web_app_tap)
_vtr_build_target(m1_footprint_tap_test web_app_tap_test)
