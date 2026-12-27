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
# examples/hello-web's hello.cpp, unchanged, on the UEFI web host's machine: one image that finds
# out at boot whether it is on Hyper-V or on KVM, and takes its clock, timer, interrupts and
# network device accordingly (decision 0208). Its twin is examples/hello-web's
# hello_web_twin_hyperv. The directory found/include comes first: its machine.hpp and
# route_nic.hpp stand in place of the host's own.
include(${VTR_ROOT}/cmake/vtr-app.cmake)
set(hello ${VTR_ROOT}/examples/hello-web)
vtr_app_uefi(NAME hello_web_hyperv SOURCES ${hello}/hello.cpp ${hello}/colors.cpp
  DEPS hyperv log sync linklocal text-grid canvas theme tls tls-stream crypto x509 telemetry http2 http3 mdns
    dhcp6 web-json stability)
target_sources(hello_web_hyperv PRIVATE ${host}/hyperv/found/src/found.cpp)
target_include_directories(hello_web_hyperv BEFORE PRIVATE ${host}/hyperv/found/include
  ${host}/hyperv/include ${CMAKE_BINARY_DIR}/vtr/hello-web/generated)
target_link_libraries(hello_web_hyperv PRIVATE vtr::throw-trace-capture vtr::platform-display)
# As vtr_app's EVENT_LOG gives hello_web: the fetcher's event-log hook, the receive loop's tap
# (virtio-net's; netvsc's loop has none) and the NIC's boot step (host_boot.hpp).
target_compile_definitions(hello_web_hyperv PRIVATE VTR_WEB_HOST_EVENT_LOG)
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

# Each boot that finds no network says what it lacks, and fails; a panic has that status too.
vtr_qemu_test(NAME web_app_hyperv_absent_qemu IMAGE web_app_hyperv TIMEOUT 60
  ARGS --cpu host --expect-status 35 --forbid "ready:|panic"
  EXPECT "hyperv refused: not running on Hyper-V")
vtr_qemu_test(NAME web_app_hyperv_without_synic_qemu IMAGE web_app_hyperv TIMEOUT 60
  ARGS --cpu host,hv-vpindex,hv-time --expect-status 35 --forbid "ready:|panic"
  EXPECT "hyperv refused: Hyper-V: no synthetic interrupt controller")
vtr_qemu_test(NAME web_app_hyperv_no_bus_qemu IMAGE web_app_hyperv TIMEOUT 60
  ARGS --cpu ${cpu} --expect-status 35 --forbid "ready:|panic"
  EXPECT "vmbus: VMBus: the host has none" "no virtio-net device" "no network device")
vtr_qemu_test(NAME web_app_hyperv_no_adapter_qemu IMAGE web_app_hyperv TIMEOUT 60
  ARGS --cpu ${cpu} ${vmbus} --expect-status 35 --forbid "ready:|panic"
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

# hello-web's own tests (examples/hello-web/CMakeLists.txt says what each checks), all of them
# on both machines: with what a Generation 2 VM promises, and on plain KVM. The console must say
# which it found. `hello_web_hyperv_qemu` is hello_web_qemu's. QEMU has no time service, and on
# Hyper-V the image does not take the RTC for UTC (decision 0209).
set(on_hyperv --cpu ${cpu} --expect "machine: Hyper-V's clock and timer"
  --rtc "none:Hyper-V offers no time service")
set(on_kvm --cpu host --expect "machine: the CPU's clock and timer")
set(hello_image $<TARGET_FILE_DIR:hello_web_hyperv>/hello_web_hyperv.img)
function(hello_hyperv_test suffix script)
  foreach(machine IN ITEMS hyperv kvm)
    set(name hello_web_hyperv${suffix}_qemu)
    if(machine STREQUAL "kvm")
      set(name hello_web_hyperv_on_kvm${suffix}_qemu)
    endif()
    add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE} ${hello}/tests/${script}
      ${hello_image} ${on_${machine}} ${ARGN})
    set_tests_properties(${name} PROPERTIES
      LABELS "netns;qemu;build-target:hello_web_hyperv" TIMEOUT 120 SKIP_RETURN_CODE 77)
  endforeach()
endfunction()
set(hello_async_frames "") # where /fail's coroutine waits, with VTR_ASYNC_FRAMES
if(VTR_ASYNC_FRAMES)
  set(hello_async_frames --async-frames)
endif()
hello_hyperv_test("" hello_qemu_test.py --display VGA,xres=1280,yres=800 --error-page
  ${hello_async_frames} --image-https --https --h3 --mdns vtr --ipv6 --memory)
hello_hyperv_test(_mdns_conflict hello_qemu_test.py --https --mdns vtr --image-https
  --mdns-conflict)
hello_hyperv_test(_dns6 hello_qemu_test.py --mdns vtr --ipv6 --image-https --dns6-only)
hello_hyperv_test(_dns6_late hello_qemu_test.py --mdns vtr --ipv6 --image-https --dns6-late)
hello_hyperv_test(_dns4 hello_qemu_test.py --mdns vtr --image-https --dns4-only)
hello_hyperv_test(_link_local link_local_qemu_test.py)
hello_hyperv_test(_serial_stall serial_stall_qemu_test.py)
# A hypervisor that offers some of Hyper-V's parts: the CPU's clock and timer serve, and the
# console says what was missing.
add_test(NAME hello_web_hyperv_partial_qemu COMMAND ${Python3_EXECUTABLE}
  ${hello}/tests/hello_qemu_test.py ${hello_image} --cpu host,hv-vpindex,hv-time
  --expect "machine: not all of Hyper-V: Hyper-V: no synthetic interrupt controller"
  --expect "machine: the CPU's clock and timer" --mdns vtr --image-https --dns4-only)
set_tests_properties(hello_web_hyperv_partial_qemu PROPERTIES
  LABELS "netns;qemu;build-target:hello_web_hyperv" TIMEOUT 120 SKIP_RETURN_CODE 77)
# No network device at all: the VMBus without an adapter, then PCI without virtio-net.
vtr_qemu_test(NAME hello_web_hyperv_no_adapter_qemu IMAGE hello_web_hyperv TIMEOUT 60
  ARGS --cpu ${cpu} ${vmbus} --expect-status 35 --forbid "ready:|panic"
  EXPECT "vmbus: version 4.0" "vmbus: no network adapter offered" "no virtio-net device")

# hello-web's image: both machines' clocks, both network devices, and hello.cpp's services. The
# web app's disk, and the other NICs, are not there. That hello_web, the image for KVM alone,
# has nothing of Hyper-V's is hello_web_footprint_no_hyperv, beside its other gates.
add_test(NAME hello_web_hyperv_footprint COMMAND ${Python3_EXECUTABLE}
  ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web_hyperv>
  --forbid "vtr::e1000::" --forbid "vtr::uring::" --forbid "vtr::hyperv::storvsc"
  --require "vtr::hyperv::netvsc::" --require "vtr::hyperv::vmbus::"
  --require "vtr::hyperv::idle_source" --require "vtr::x86_64::idle_source"
  --require "vtr::virtio::" --require "uefi_host::choose_clock"
  --require "vtr::http3::" --require "vtr::platform::reset")
set_tests_properties(hello_web_hyperv_footprint PROPERTIES
  LABELS "footprint;build-target:hello_web_hyperv" TIMEOUT 60)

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
