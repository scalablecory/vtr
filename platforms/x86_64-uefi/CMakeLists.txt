cmake_minimum_required(VERSION 3.28)
project(vtr-x86-64-uefi VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The composition root (decision 0025): the machine is hal/x86_64, the firmware hal/uefi;
# this links them, owns efi_main, the memory provider and heap, and the C/C++ runtime.
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  set(runtime ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/runtime.cpp)
  set(display ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/display.cpp)
  set(trace ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/trace.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/frame_names.cpp)
  vtr_library(NAME x86_64-uefi KIND platform
    DEPS core random time coro executor allocators buffer pci acpi machine x86_64 uefi unwind
      throw-trace
    SOURCES src/entry.cpp src/smp.cpp ${runtime} ${display} ${trace})
  # The C runtime functions must not be turned back into calls to themselves.
  set_source_files_properties(${runtime} PROPERTIES COMPILE_OPTIONS -fno-builtin)
  # The display's opt-in: the entry that finds the firmware's framebuffer before boot
  # services end (display.cpp). An image without it keeps efi_main as its entry and links
  # none of the display's code.
  add_library(vtr_platform_display INTERFACE)
  add_library(vtr::platform-display ALIAS vtr_platform_display)
  target_link_libraries(vtr_platform_display INTERFACE vtr_x86_64_uefi)
  target_link_options(vtr_platform_display INTERFACE
    LINKER:-e,vtr_display_efi_main LINKER:-u,vtr_display_efi_main)

  # An image whose code disagrees with the runtime on the allocators' configuration does
  # not link (review CA-3): built on its own, the link error must name the symbol.
  vtr_uefi_image(NAME alloc_config_mismatch SOURCES tests/alloc_config_mismatch.cpp
    DEPS x86_64-uefi NOT_BUILT)
  target_compile_options(alloc_config_mismatch PRIVATE
    -UVTR_ALLOC_CPU_CHUNK_BYTES -DVTR_ALLOC_CPU_CHUNK_BYTES=65536)
  add_test(NAME alloc_config_mismatch_link
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target alloc_config_mismatch)
  set_tests_properties(alloc_config_mismatch_link PROPERTIES
    LABELS build-nothing # the test is itself the build
    PASS_REGULAR_EXPRESSION
    "undefined symbol: vtr_alloc_config_cpus${VTR_MAX_CORES}_chunk65536_pages2097152")

  vtr_uefi_image(NAME boot_smoke SOURCES smoke/boot_smoke.cpp)
  vtr_qemu_test(NAME boot_smoke_qemu IMAGE boot_smoke EXPECT "vtr boot smoke: hello" TIMEOUT 60)

  vtr_uefi_image(NAME tick_demo SOURCES demo/tick_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME tick_demo_qemu IMAGE tick_demo TIMEOUT 60
    EXPECT "tick fast 5 at" "tick slow 2 at" "ticks done in" "boot: firmware"
           "interrupt handoff: 10 of 10 delivered" "device irqs 10")
  # The image code of the usage guides of acpi, cxxabi, x86_64 and xhci, booted: their example
  # files themselves.
  vtr_uefi_image(NAME guides_demo SOURCES demo/guides_demo.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../../libraries/platform/acpi/examples/acpi_image.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../../libraries/core/cxxabi/examples/cxxabi_image.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../../hal/x86_64/examples/x86_64_strobe.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../../hal/xhci/examples/xhci_pc.cpp
    DEPS x86_64-uefi executor usb xhci)
  vtr_qemu_test(NAME guides_qemu IMAGE guides_demo TIMEOUT 60
    ARGS --device pcie-root-port,id=rp0,chassis=1 --device qemu-xhci,id=xhci,bus=rp0
    --blank-disk 16 --drive "if=none,id=stick,format=raw,file={tmp}/disk.img"
    --device usb-storage,drive=stick,bus=xhci.0,port=1
    --device usb-kbd,bus=xhci.0,port=2 --device usb-hub,bus=xhci.0,port=4
    EXPECT "guides: acpi: [1-9][0-9]* processors"
           "valve open[^a-z]*coffee[^a-z]*valve closed"
           "valve open[^a-z]*valve closed[^a-z]*the pump does not turn"
           "strobe: 100 flashes, 0 too early" "strobe: the latest was [0-9]+ us late"
           "guides: usb: port 1, USB 3: 46f4:0001, a stick or a disk"
           "guides: usb: port 6, USB 2: 0627:0001, a keyboard"
           "guides: usb: port 8, USB 2: 0409:55aa, a hub" "guides: usb: woken [1-9]"
           "guides demo ok")
  # The program of unwind's usage guide: the way to a place, and to a crash, by function.
  vtr_uefi_image(NAME guides_panic_demo SOURCES demo/guides_panic_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME guides_panic_qemu IMAGE guides_panic_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "vtr: null pointer dereference"
    # The image's own names (its table), then the symbolizer's, which sees the inlined calls.
    SYMBOLIZED "#0 0x[0-9a-f]+ vtr::platform::app_main\\(\\)\\+0x[0-9a-f]+    fill\\(tank&\\)"
               "\\(interrupted\\) vtr::platform::app_main\\(\\)\\+0x[0-9a-f]+    make_coffee\\(tank const\\*\\)")
  # The image code of virtio's usage guide, on a disk that says "starts: " (the boot disk, a
  # virtio disk too, does not) and on a network card on QEMU's user network.
  set(virtio_guide ${CMAKE_CURRENT_LIST_DIR}/../../hal/virtio/examples)
  vtr_uefi_image(NAME guides_virtio_demo SOURCES demo/guides_virtio_demo.cpp
    ${virtio_guide}/virtio_disk.cpp ${virtio_guide}/virtio_image.cpp
    ${virtio_guide}/virtio_network.cpp DEPS x86_64-uefi virtio dhcp netstack)
  vtr_qemu_test(NAME guides_virtio_qemu IMAGE guides_virtio_demo TIMEOUT 60
    ARGS --netdev user,id=n0 --blank-disk 1 --disk-text "0=starts: "
    --drive "if=none,id=d0,format=raw,file={tmp}/disk.img" --device virtio-blk-pci,drive=d0
    EXPECT "start number 1" "start number 2" "my address: 10.0.2.15" "guides virtio demo ok")
  # The image code of nvme's usage guide, on two drives, the second with blocks of 4096 bytes. It
  # writes to neither.
  vtr_uefi_image(NAME guides_nvme_demo SOURCES demo/guides_nvme_demo.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../../hal/nvme/examples/nvme_pc.cpp
    DEPS x86_64-uefi nvme partition executor)
  vtr_qemu_test(NAME guides_nvme_qemu IMAGE guides_nvme_demo TIMEOUT 60
    ARGS --blank-disk 64 --disk-unchanged
    --drive "if=none,id=d0,format=raw,file={tmp}/disk.img" --device nvme,drive=d0,serial=1
    --drive "if=none,id=d1,format=raw,file.driver=null-co,file.size=1G,file.read-zeroes=on"
    --device nvme,drive=d1,serial=2,logical_block_size=4096,physical_block_size=4096
    EXPECT "67 MB, in blocks of 512 bytes" "1073 MB, in blocks of 4096 bytes" "no partitions"
           "2 drives, woken")
  # The image code of e1000's usage guide, on both chips, and on a network whose router has
  # another address.
  vtr_uefi_image(NAME guides_e1000_demo SOURCES demo/guides_e1000_demo.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../../hal/e1000/examples/e1000_pc.cpp
    DEPS x86_64-uefi e1000 ethernet executor pools)
  vtr_qemu_test(NAME guides_e1000_qemu IMAGE guides_e1000_demo TIMEOUT 60
    ARGS --more-netdev user,id=n1 --device e1000e,netdev=n1,romfile=
    --more-netdev user,id=n2 --device igb,netdev=n2,romfile=
    --more-netdev user,id=n3,net=192.168.7.0/24 --device e1000e,netdev=n3,romfile=
    EXPECT "82574L: good" "82574L: no router answers" "82576: good"
           "3 cards, woken [1-9]")
  # The program of uefi's usage guide, which has the firmware's entry itself: its shutdown
  # ends QEMU with 0. Nothing of this platform is in it.
  set(uefi_guide ${CMAKE_CURRENT_LIST_DIR}/../../hal/uefi/examples)
  vtr_uefi_image(NAME guides_uefi_demo SOURCES ${uefi_guide}/uefi_first.cpp
    DEPS uefi x86_64 c-functions FILES ${uefi_guide}/greeting.txt)
  vtr_qemu_test(NAME guides_uefi_qemu IMAGE guides_uefi_demo TIMEOUT 60
    ARGS --expect-status 0
    EXPECT "Good morning. This text is a file on the stick." "clock:  .......... seconds since 1970" "clock:  [0-9]+ s" # the guide has the dots
           "screen: 1280 x 800" "memory: [1-9][0-9]+ MiB are free, in [1-9][0-9]* pieces"
           "memory: ... MiB are free, in . pieces" "the largest has ... MiB"
           "the largest has [1-9][0-9]+ MiB")
  # platform::reset(): QEMU's -no-reboot ends the guest with 0 there, finish() with another.
  vtr_uefi_image(NAME reset_demo SOURCES demo/reset_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME reset_qemu IMAGE reset_demo TIMEOUT 60
    ARGS --expect-status 0 --forbid "finished with status" EXPECT "reset demo: resetting")
  # A console that nobody reads for 8 s, twice (machine::serial_line): one bounded wait,
  # then what was lost; and a panic that nobody hears still ends the image.
  vtr_uefi_image(NAME console_stall_demo
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/console_stall_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME console_stall_qemu IMAGE console_stall_demo TIMEOUT 60
    ARGS --pause-after "nobody reads now" --pause-seconds 8 --expect-status 35
    --forbid "FAILED" EXPECT "vtr: console: [0-9]+ characters lost" "console stall: ok")
  # Several cores (decision 0037): each with its own executor, timer and interrupts. Not in
  # a single-core build (kvm-x86_64-1core, VTR_MAX_CORES 1).
  if(VTR_MAX_CORES GREATER 1)
  set(smp_demo ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/smp_demo.cpp)
  vtr_uefi_image(NAME smp_demo SOURCES ${smp_demo} DEPS x86_64-uefi)
  vtr_qemu_test(NAME smp_qemu IMAGE smp_demo TIMEOUT 60 ARGS --smp 4
    EXPECT "smp: 4 of 4 cores started" "core 3: id 3, 20 of 20 handoffs" "smp demo ok")
  # Too few pages for every core's frames: the cores without are not started (CA-5).
  vtr_uefi_image(NAME smp_short_demo SOURCES ${smp_demo} DEPS x86_64-uefi)
  target_compile_definitions(smp_short_demo PRIVATE VTR_SMP_SHORT)
  vtr_qemu_test(NAME smp_short_qemu IMAGE smp_short_demo TIMEOUT 60 ARGS --smp 4
    EXPECT "coroutine frames: " "smp short ok")
  # The cross-core doorbell: an IPI wakes the other core (M3 review M3A-6).
  vtr_uefi_image(NAME smp_doorbell_demo SOURCES ${smp_demo} DEPS x86_64-uefi sync)
  target_compile_definitions(smp_doorbell_demo PRIVATE VTR_SMP_DOORBELL)
  vtr_qemu_test(NAME smp_doorbell_qemu IMAGE smp_doorbell_demo TIMEOUT 60 ARGS --smp 2
    EXPECT "smp doorbell: 2000 and 2000 of 2000 messages" "smp doorbell ok")
  # Four cores print at once; no line may reach the console broken (one write or print
  # at a time once other cores run; smp_overflow_qemu lost its expected line to that).
  vtr_uefi_image(NAME smp_console_demo SOURCES ${smp_demo} DEPS x86_64-uefi)
  target_compile_definitions(smp_console_demo PRIVATE VTR_SMP_CONSOLE)
  vtr_qemu_test(NAME smp_console_qemu IMAGE smp_console_demo TIMEOUT 60 ARGS --smp 4
    --forbid "^(?!<([0-9]):[0-9]{3}:\\1{32}>\\r?$).*[<>].*$"
    EXPECT "<3:099:3{32}>" "smp console: 4 cores printed" "smp console ok")
  vtr_uefi_image(NAME smp_overflow_demo SOURCES ${smp_demo} DEPS x86_64-uefi)
  target_compile_definitions(smp_overflow_demo PRIVATE VTR_SMP_OVERFLOW)
  vtr_qemu_test(NAME smp_overflow_qemu IMAGE smp_overflow_demo TIMEOUT 60 ARGS --smp 2
    --expect-status 35 EXPECT "vtr: stack overflow .core 1 stack, 256 KiB" "vtr exception 8 #DF")
  endif()
  vtr_uefi_image(NAME entropy_test SOURCES tests/entropy_test.cpp DEPS x86_64-uefi random)
  # The guest sees the host's instructions; on a host without RDSEED the RDRAND fallback
  # runs. Both paths and the health checks are covered on the host by random_test with a
  # scripted fake (QEMU 8.2's TCG, which models RDSEED, has no x2APIC to boot the platform),
  # and the real instructions by x86_64_entropy_test.
  vtr_qemu_test(NAME entropy_contract_qemu IMAGE entropy_test TIMEOUT 60
    EXPECT "rdrand 1" "entropy contract ok")
  # NO_TRACE_NAMES (decision 0107 item 10): the image that turns its name table off, whose
  # crash prints addresses for symbolize.py; its gate holds the table's absence.
  vtr_uefi_image(NAME fault_demo SOURCES demo/fault_demo.cpp DEPS x86_64-uefi NO_TRACE_NAMES)
  vtr_qemu_test(NAME fault_demo_qemu IMAGE fault_demo TIMEOUT 60
    EXPECT "vtr exception 6 #UD" ARGS --expect-status 35)
  if(VTR_BUILD_TESTS)
    add_test(NAME fault_demo_footprint_no_names COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:fault_demo>
      --require "^vtr_panic_handler$" --forbid "^vtr_frame_name$" --forbid "^__trace_names$"
      --forbid "name_table")
    set_tests_properties(fault_demo_footprint_no_names PROPERTIES
      LABELS "footprint;build-target:fault_demo" TIMEOUT 60)
  endif()
  vtr_uefi_image(NAME stack_overflow_demo SOURCES demo/stack_overflow_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME stack_overflow_qemu IMAGE stack_overflow_demo TIMEOUT 60
    EXPECT "vtr: stack overflow .main stack, 256 KiB" "vtr exception 8 #DF"
    ARGS --expect-status 35)
  # The memory map's regions, and the system pages growing by chunks and giving them back.
  vtr_uefi_image(NAME memory_demo SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/memory_demo.cpp
    DEPS x86_64-uefi)
  vtr_qemu_test(NAME memory_qemu IMAGE memory_demo TIMEOUT 60 EXPECT "memory demo ok")
  # The memory providers' contracts on this machine, and the page sizes that map its memory.
  vtr_uefi_image(NAME paging_demo SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/paging_demo.cpp
    DEPS x86_64-uefi)
  vtr_qemu_test(NAME paging_qemu IMAGE paging_demo TIMEOUT 60 EXPECT "paging demo ok")
  # An image without memory ends, and says what had none: the page heap, and a pool.
  set(no_memory ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/tests/out_of_memory_demo.cpp)
  vtr_uefi_image(NAME out_of_pages_demo SOURCES ${no_memory} DEPS x86_64-uefi pools)
  vtr_qemu_test(NAME out_of_pages_qemu IMAGE out_of_pages_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "out of memory: page heap, 1048576 bytes")
  vtr_uefi_image(NAME out_of_buffers_demo SOURCES ${no_memory} DEPS x86_64-uefi pools)
  target_compile_definitions(out_of_buffers_demo PRIVATE OUT_OF_BUFFERS)
  vtr_qemu_test(NAME out_of_buffers_qemu IMAGE out_of_buffers_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "out of memory: buffer pool, 2048 bytes")
  # The general heap under churn, and the page tables after it.
  vtr_uefi_image(NAME gheap_demo SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/gheap_demo.cpp
    DEPS x86_64-uefi gheap)
  vtr_qemu_test(NAME gheap_qemu IMAGE gheap_demo TIMEOUT 60 EXPECT "gheap demo ok")
  if(VTR_BUILD_TESTS AND VTR_MAX_CORES EQUAL 1)
    # On one core the heap has no atomic instruction, inlined into its caller included.
    # The image's first function, app_main as a rule, is listed as __text_start (uefi.ld).
    add_test(NAME gheap_single_core_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:gheap_demo>
      --require "vtr::gheap::"
      --atomics-only-in "^(?!.*(vtr::gheap::|app_main|__text_start))")
    set_tests_properties(gheap_single_core_footprint PROPERTIES
      LABELS "footprint;build-target:gheap_demo")
  endif()
  vtr_uefi_image(NAME mmio_demo SOURCES demo/mmio_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME mmio_qemu IMAGE mmio_demo TIMEOUT 60 EXPECT "mmio demo ok")
  # RAM in the GiB below 4 GiB, where q35 has devices alone: `pc` puts up to 3.5 GiB below it.
  vtr_uefi_image(NAME cached_ram_demo SOURCES demo/cached_ram_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME cached_ram_qemu IMAGE cached_ram_demo TIMEOUT 60
    EXPECT "below 4 GiB up to d[0-9a-f]+, 0 pages uncached" "cached ram demo ok"
    ARGS --machine pc --memory 3500 --smp 4)
  # Many cores and network cards make a map of many small ranges, which cost more page tables than
  # there are for them unless neighbours are joined: 380 pages of RAM would stay uncached.
  set(nine_cards "")
  foreach(card RANGE 1 9)
    list(APPEND nine_cards --device virtio-net-pci)
  endforeach()
  vtr_qemu_test(NAME cached_ram_edges_qemu IMAGE cached_ram_demo TIMEOUT 60
    EXPECT "pages of RAM, 0 of them uncached" "cached ram demo ok"
    ARGS --forbid "are not cached" --machine pc --memory 3300 --smp 16 ${nine_cards})
  # PCI configuration through the MCFG's ECAM window (q35), and through the ports alone
  # where there is none (i440FX).
  vtr_uefi_image(NAME pci_config_demo SOURCES demo/pci_config_demo.cpp DEPS x86_64-uefi)
  # A root port (PCI Express: extended capabilities) with a device behind it, on bus 1.
  vtr_qemu_test(NAME pci_config_qemu IMAGE pci_config_demo TIMEOUT 60
    EXPECT "pci config demo ok"
    ARGS --device pcie-root-port,id=rp0,chassis=1 --device virtio-rng-pci,bus=rp0)
  vtr_uefi_image(NAME pci_config_nomcfg_demo SOURCES demo/pci_config_demo.cpp DEPS x86_64-uefi)
  target_compile_definitions(pci_config_nomcfg_demo PRIVATE VTR_EXPECT_NO_MCFG=1)
  vtr_qemu_test(NAME pci_config_nomcfg_qemu IMAGE pci_config_nomcfg_demo TIMEOUT 60
    EXPECT "pci config demo ok" ARGS --machine pc)
  # Page permissions: each forbidden access ends in a diagnosed #PF, not a reset or a
  # silent success. The trace goes through the fault into the function that failed.
  foreach(fault IN ITEMS "1;null_deref;null pointer dereference"
                         "2;write_text;write to a read-only page"
                         "3;exec_data;execution of a no-execute page")
    list(GET fault 0 n)
    list(GET fault 1 name)
    list(GET fault 2 says)
    vtr_uefi_image(NAME ${name}_demo SOURCES demo/page_fault_demo.cpp DEPS x86_64-uefi)
    target_compile_definitions(${name}_demo PRIVATE VTR_FAULT=${n})
    set(failed "#[0-9]+ 0x[0-9a-f]+ \\(interrupted\\) +vtr::platform::app_main\\(\\)")
    if(name STREQUAL "exec_data") # what it runs is no function: the address, and no caller
      set(failed "#[0-9]+ 0x[0-9a-f]+ \\(interrupted\\)")
    endif()
    vtr_qemu_test(NAME ${name}_qemu IMAGE ${name}_demo TIMEOUT 60
      EXPECT "vtr: ${says}" "vtr exception 14 #PF" ARGS --expect-status 35
      SYMBOLIZED ${failed})
  endforeach()
  # The local APIC set up a second time: refused, or the new mode holds.
  foreach(second IN ITEMS "1;xapic;35;vtr panic: the local APIC is in x2APIC mode"
                          "2;x2apic;33;setup demo ok")
    list(GET second 0 n)
    list(GET second 1 name)
    list(GET second 2 status)
    list(GET second 3 says)
    vtr_uefi_image(NAME setup_${name}_demo SOURCES demo/setup_demo.cpp DEPS x86_64-uefi)
    target_compile_definitions(setup_${name}_demo PRIVATE VTR_SETUP=${n})
    vtr_qemu_test(NAME setup_${name}_qemu IMAGE setup_${name}_demo TIMEOUT 60
      EXPECT "${says}" ARGS --expect-status ${status} --forbid "setup taken")
  endforeach()
  # The runtime's memory functions, timed in the guest (labels: not part of the test run's
  # verdict on speed; it checks the candidates' results).
  vtr_uefi_image(NAME runtime_bench SOURCES benchmarks/runtime_bench.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME runtime_bench_qemu IMAGE runtime_bench TIMEOUT 120 EXPECT "runtime bench ok")

  # The display (decision 0108 item 28): the firmware's GOP framebuffer, drawn on with
  # text_grid, the screendump compared with the harness's rendering of the serial log.
  # Two VGA sizes; and no display device at all, which is no display and no error.
  set(display_demo ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/display_demo.cpp)
  vtr_uefi_image(NAME display_demo SOURCES ${display_demo} DEPS x86_64-uefi text-grid)
  target_link_libraries(display_demo PRIVATE vtr::platform-display)
  foreach(size IN ITEMS "1024;768" "1280;800")
    list(GET size 0 w)
    list(GET size 1 h)
    vtr_qemu_test(NAME display_${w}x${h}_qemu IMAGE display_demo TIMEOUT 60
      EXPECT "display: ${w}x${h}, .*write-combining" "display demo ok"
      ARGS --device VGA,xres=${w},yres=${h} --screendump-after "ready for a screendump"
           --screen-text)
  endforeach()
  vtr_uefi_image(NAME display_none_demo SOURCES ${display_demo} DEPS x86_64-uefi text-grid)
  target_link_libraries(display_none_demo PRIVATE vtr::platform-display)
  target_compile_definitions(display_none_demo PRIVATE VTR_DISPLAY_NONE)
  vtr_qemu_test(NAME display_none_qemu IMAGE display_none_demo TIMEOUT 60
    EXPECT "display: none .no Graphics Output Protocol." "display demo ok" ARGS --no-vga)
  include(${CMAKE_CURRENT_LIST_DIR}/hyperv.cmake)
  # An image without the display links none of it (strict pay-for-use).
  if(VTR_BUILD_TESTS)
    add_test(NAME display_footprint_absent COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:tick_demo>
      --forbid "vtr::text_grid::" --forbid "vtr_display_efi_main"
      --forbid "vtr::platform::display" --forbid "locate_framebuffer"
      --forbid "map_write_combining")
    set_tests_properties(display_footprint_absent PROPERTIES
      LABELS "footprint;build-target:tick_demo")
    # Nor the RTC's reading (rtc_seconds), which only an image that calls it links.
    add_test(NAME rtc_footprint_absent COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:tick_demo>
      --forbid "rtc_seconds" --forbid "read_rtc" --forbid "unix_seconds")
    set_tests_properties(rtc_footprint_absent PROPERTIES
      LABELS "footprint;build-target:tick_demo")
  endif()
endif()
# Host tests of the machine and firmware code are in hal/x86_64 and hal/uefi.
