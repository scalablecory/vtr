# The UEFI images on virtio-net (uefi.cpp, on the UEFI web host's machine:
# platforms/web-host/uefi): the shipped image serves the greeting only; web_app_uefi_test
# adds the test services (TCP discard and chargen, /stats) that the composition tests and
# measurements use. The platform of the build tree's architecture (x86_64-uefi or
# aarch64-uefi). The TLS images are tls.cmake's, the Intel NICs' intel.cmake's.
if(NOT (VTR_FREESTANDING AND VTR_PLATFORM MATCHES "^(x86_64|aarch64)-uefi$"))
  return()
endif()
include(${VTR_ROOT}/cmake/vtr-app.cmake)
vtr_app_uefi(NAME web_app_uefi SOURCES uefi.cpp DEPS ${web_app_deps})
vtr_app_uefi(NAME web_app_uefi_test SOURCES uefi.cpp DEPS ${web_app_deps})
target_compile_definitions(web_app_uefi_test PRIVATE VTR_WEB_APP_TEST_SERVICES)
if(NOT VTR_BUILD_TESTS)
  return()
endif()
add_test(NAME m1_uefi COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
  uefi $<TARGET_FILE_DIR:web_app_uefi_test>/web_app_uefi_test.img --arch ${VTR_UEFI_ARCH})
set_tests_properties(m1_uefi PROPERTIES LABELS "netns;m1;qemu;build-target:web_app_uefi_test" TIMEOUT 180)
# The shipped image boots, takes a lease and answers HTTP and mDNS, and serves no test
# service.
add_test(NAME m1_uefi_shipped COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
  uefi $<TARGET_FILE_DIR:web_app_uefi>/web_app_uefi.img --shipped --arch ${VTR_UEFI_ARCH})
set_tests_properties(m1_uefi_shipped PROPERTIES
  LABELS "netns;m1;qemu;build-target:web_app_uefi" TIMEOUT 180)
# An idle image takes no timer wakeups beyond protocol timers and its 30 s counter dump.
add_test(NAME m1_uefi_idle COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
  uefi $<TARGET_FILE_DIR:web_app_uefi>/web_app_uefi.img --idle --arch ${VTR_UEFI_ARCH})
set_tests_properties(m1_uefi_idle PROPERTIES
  LABELS "netns;m1;qemu;build-target:web_app_uefi" TIMEOUT 180)
# tools/run.py's serve mode: the shipped image booted with a host port forwarded over
# QEMU's user-mode network, GET / through it, then Ctrl-C stops the guest.
if(VTR_UEFI_ARCH STREQUAL "x86_64")
  add_test(NAME run_serve_uefi COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/tests/run_serve.py --host uefi-x86_64 --build-dir ${CMAKE_BINARY_DIR})
  set_tests_properties(run_serve_uefi PROPERTIES
    LABELS "qemu;build-target:web_app_uefi" TIMEOUT 60)
endif()
# Interoperability and impairment (udhcpd, Avahi, wrk, Linux TCP options, tc netem).
add_test(NAME interop_uefi COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py
  uefi $<TARGET_FILE_DIR:web_app_uefi_test>/web_app_uefi_test.img --arch ${VTR_UEFI_ARCH})
# The impairment rows as their own tests, three each, so that each stays under a minute.
foreach(half 1 2)
  add_test(NAME interop_uefi_netem_${half} COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py
    uefi $<TARGET_FILE_DIR:web_app_uefi_test>/web_app_uefi_test.img --netem-only ${half}
    --arch ${VTR_UEFI_ARCH})
endforeach()
set_tests_properties(interop_uefi interop_uefi_netem_1 interop_uefi_netem_2 PROPERTIES
  LABELS "netns;m1;qemu;interop;build-target:web_app_uefi_test" TIMEOUT 600)
# M1 footprint gate: the bootable image carries no io_uring code and, as shipped, no
# test service (the counters still go to the serial console every 30 s). Coroutine
# frames choose their default-pool bucket at compile time: no out-of-line
# buckets::index or frame operators, shared by every coroutine.
add_test(NAME m1_footprint_uefi COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
  $<TARGET_FILE:web_app_uefi> --forbid "vtr::uring::" --forbid "io_uring"
  --forbid "buckets::index" --forbid "frame_allocation::operator"
  --forbid "frame_deallocate" --forbid "default_pool::deallocate[(]void"
  --forbid "format_http_date" --forbid "response_stream" --forbid "body_reader"
  --forbid "serve_bulk" --forbid "bulk_session" --forbid "native_test_services<"
  --require "native_mdns<"
  --forbid "spsc_ring" --forbid "mpsc_ring" --forbid "wake_flag" --forbid "pipelined_client"
  # Storage is not selected (decision 0051): no block, partition, FAT, exFAT, virtio-blk
  # or NVMe code.
  --forbid "vtr::block::" --forbid "vtr::partition::" --forbid "vtr::fat::"
  --forbid "vtr::exfat::" --forbid "blk_device" --forbid "vtr::nvme::"
  # The Intel NIC drivers are other images' (decision 0060).
  --forbid "vtr::e1000::"
  # The router splits an absolute-form target without uri's full parse (decision 0101
  # item 10): no authority or reference parse (the IPv6 grammar it keeps, to refuse a
  # malformed IP literal).
  --forbid "uri::parse_authority" --forbid "uri::parse[(]"
  --require "uri::split_absolute_target"
  --require "vtr::virtio::" --require "vtr::net::stack" --require "vtr::platform::"
  --require "stack::on_tcp" ${m1_forbid_ipv6} ${m1_forbid_tls})
add_test(NAME m1_footprint_uefi_test COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
  $<TARGET_FILE:web_app_uefi_test> --require "serve_bulk" --require "tso_pool"
  --require "native_test_services<" --require "native_mdns<"
  --forbid "vtr::e1000::" ${m1_forbid_tls})
set_tests_properties(m1_footprint_uefi m1_footprint_uefi_test PROPERTIES
  LABELS "m1;footprint")
_vtr_build_target(m1_footprint_uefi web_app_uefi)
_vtr_build_target(m1_footprint_uefi_test web_app_uefi_test)
# A single-core build (kvm-x86_64-1core): atomics only in the interrupt handoff, none in
# the allocators or the frame path. The image defines no interrupt hook, so the stubs'
# `vtr_isr_route` is the weak alias at the dispatch's address
# (hal/x86_64/include/vtr/x86_64/interrupt_hook.hpp), and the disassembly may name the
# handoff's code by either symbol: `--alias` checks it is still the alias.
if(VTR_MAX_CORES EQUAL 1)
  add_test(NAME m1_footprint_uefi_1core COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_uefi>
    --forbid "vtr_cpu_index" --forbid "alloc::concurrent"
    --alias vtr_isr_route=vtr_isr_dispatch
    --atomics-only-in "^vtr_isr_(dispatch|route)$" --atomics-only-in "interrupt_source::poll")
  set_tests_properties(m1_footprint_uefi_1core PROPERTIES
    LABELS "m1;footprint;build-target:web_app_uefi")
endif()
