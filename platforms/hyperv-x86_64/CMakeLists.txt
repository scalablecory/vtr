cmake_minimum_required(VERSION 3.28)
project(vtr-hyperv-x86_64 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The Hyper-V composition: the M1 web application (examples/web-app/hyperv.cpp) for a
# Generation 2 virtual machine, on the x86_64-uefi platform and hal/hyperv. Its simulated
# twin, m1_sim_hyperv, is defined beside the other twins (examples/web-app/cmake/hyperv.cmake).
if(NOT (VTR_FREESTANDING AND VTR_PLATFORM STREQUAL "x86_64-uefi"))
  return()
endif()
include(${VTR_ROOT}/cmake/vtr-native.cmake)
set(app ${VTR_ROOT}/examples/web-app)
include(${app}/cmake/common.cmake) # web_app_deps, m1_forbid_*
vtr_require(x86_64-uefi)
set(host ${VTR_ROOT}/platforms/web-host)
# virtio-net is the UEFI web host's bring-up of it alone, without that host's machine.
set(sources ${app}/hyperv.cpp ${host}/uefi/src/virtio_nic.cpp)
set(deps x86_64-uefi hyperv virtio pci dns dhcp netstack allocators buffer random sync
  ${web_app_deps})
vtr_uefi_image(NAME web_app_hyperv SOURCES ${sources} DEPS ${deps})
vtr_uefi_image(NAME web_app_hyperv_test SOURCES ${sources} DEPS ${deps})
foreach(image IN ITEMS web_app_hyperv web_app_hyperv_test)
  target_include_directories(${image} PRIVATE ${host}/hyperv/include ${host}/uefi/include
    ${host}/common/include)
endforeach()
# What the hypervisor costs, timed in the guest.
vtr_uefi_image(NAME hyperv_guest_bench SOURCES benchmarks/guest_bench.cpp
  DEPS x86_64-uefi hyperv executor)
target_compile_definitions(web_app_hyperv_test PRIVATE VTR_WEB_APP_TEST_SERVICES)
if(NOT VTR_BUILD_TESTS)
  return()
endif()

# What a Generation 2 VM promises its guest, and no more: no x2APIC, no TSC-deadline timer.
# VMBus is QEMU's bus with the one device it has.
set(cpu host,hv-vpindex,hv-time,hv-synic,hv-stimer,-x2apic,-tsc-deadline)
set(vmbus --device vmbus-bridge --device hv-balloon)

vtr_qemu_test(NAME hyperv_guest_bench_qemu IMAGE hyperv_guest_bench TIMEOUT 60
  ARGS --cpu ${cpu} EXPECT "hypercall +[0-9]+" "sleep of 200 us +late by [0-9]+" "guest bench ok")

# Each boot that finds no network says what it lacks, and fails.
vtr_qemu_test(NAME web_app_hyperv_absent_qemu IMAGE web_app_hyperv TIMEOUT 60
  ARGS --cpu host --expect-status 35 --forbid "ready:"
  EXPECT "hyperv refused: not running on Hyper-V")
vtr_qemu_test(NAME web_app_hyperv_without_synic_qemu IMAGE web_app_hyperv TIMEOUT 60
  ARGS --cpu host,hv-vpindex,hv-time --expect-status 35 --forbid "ready:"
  EXPECT "hyperv refused: Hyper-V: no synthetic interrupt controller")
vtr_qemu_test(NAME web_app_hyperv_no_bus_qemu IMAGE web_app_hyperv TIMEOUT 60
  ARGS --cpu ${cpu} --expect-status 35 --forbid "ready:"
  EXPECT "vmbus: VMBus: the host has none" "no virtio-net device" "no network device")
vtr_qemu_test(NAME web_app_hyperv_no_adapter_qemu IMAGE web_app_hyperv TIMEOUT 60
  ARGS --cpu ${cpu} ${vmbus} --expect-status 35 --forbid "ready:"
  EXPECT "vmbus: version 4.0" "vmbus: no network adapter offered" "no network device")

# The whole M1 test on Hyper-V's clock, timer and interrupts, the network virtio-net's: with
# the bus, without it, and from the disk a Generation 2 VM boots.
function(hyperv_m1_test name image)
  add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE} ${app}/tests/m1_test.py uefi
    $<TARGET_FILE_DIR:${image}>/${image}.img --cpu ${cpu} ${ARGN})
  set_tests_properties(${name} PROPERTIES
    LABELS "netns;m1;qemu;build-target:${image}" TIMEOUT 180)
endfunction()
hyperv_m1_test(m1_hyperv web_app_hyperv_test ${vmbus})
hyperv_m1_test(m1_hyperv_shipped web_app_hyperv --shipped --vhdx ${vmbus})
hyperv_m1_test(m1_hyperv_no_bus web_app_hyperv --shipped)

# The two network devices, the disk's controller and the bus are there; the other NICs, the
# web host's own machine, IPv6, TLS and, as shipped, the test services are not.
add_test(NAME hyperv_x86_64_footprint COMMAND ${Python3_EXECUTABLE}
  ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_hyperv>
  --forbid "vtr::e1000::" --forbid "vtr::uring::" --forbid "vtr::nvme::"
  --forbid "blk_device" --forbid "uefi_host::detail::start_platform"
  --forbid "serve_bulk" --forbid "bulk_session" ${m1_forbid_ipv6} ${m1_forbid_tls}
  --require "vtr::hyperv::netvsc::" --require "vtr::hyperv::storvsc::"
  --require "vtr::hyperv::vmbus::" --require "vtr::virtio::"
  --require "vtr::net::stack" --require "vtr::platform::reset")
add_test(NAME hyperv_x86_64_footprint_test COMMAND ${Python3_EXECUTABLE}
  ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_hyperv_test>
  --forbid "vtr::e1000::" --forbid "vtr::platform::reset" ${m1_forbid_tls}
  --require "serve_bulk")
set_tests_properties(hyperv_x86_64_footprint PROPERTIES
  LABELS "m1;footprint;build-target:web_app_hyperv")
set_tests_properties(hyperv_x86_64_footprint_test PROPERTIES
  LABELS "m1;footprint;build-target:web_app_hyperv_test")
