# hal/hyperv booted under QEMU/KVM's hv-* properties (included by CMakeLists.txt here).
# QEMU enforces the dependencies between the properties, so a test "without" one drops a
# property nothing else needs, or a whole set.
vtr_uefi_image(NAME hyperv_demo SOURCES demo/hyperv_demo.cpp DEPS x86_64-uefi hyperv async-io)
set(hv host,hv-vpindex,hv-time,hv-synic,hv-stimer)
set(hv_all ${hv},hv-stimer-direct,hv-frequencies)
set(no_apic_features -x2apic,-tsc-deadline)
set(hv_ok "reference page valid" "hyperv: messages ok" "hyperv: events ok"
  "hyperv: 10 handoffs, 2000 sleeps" "hyperv demo ok")

# Name, CPU, how the timer interrupts, how the local APIC is reached.
foreach(boot IN ITEMS
    "hyperv_direct_qemu|${hv_all}|vector|x2APIC"
    "hyperv_message_qemu|${hv}|message|x2APIC"
    # Neither the x2APIC nor the TSC-deadline timer: Hyper-V promises a guest neither.
    "hyperv_no_apic_features_qemu|${hv_all},${no_apic_features}|vector|MMIO"
    "hyperv_no_apic_features_message_qemu|${hv},${no_apic_features}|message|MMIO"
    "hyperv_no_x2apic_qemu|${hv_all},-x2apic|vector|MMIO"
    # With hv-vapic the hypervisor offers and recommends its MSRs for the APIC, as Hyper-V does.
    "hyperv_apic_msrs_qemu|${hv_all},${no_apic_features},hv-vapic|vector|MMIO"
    "hyperv_no_tsc_deadline_qemu|${hv_all},-tsc-deadline|vector|x2APIC")
  string(REPLACE "|" ";" boot "${boot}")
  list(GET boot 0 name)
  list(GET boot 1 cpu)
  list(GET boot 2 timer)
  list(GET boot 3 apic)
  set(apic_says "vtr: x86-64")
  if(cpu MATCHES "hv-vapic")
    set(apic_says "interrupts are sent and ended through Hyper-V's MSRs")
  elseif(apic STREQUAL "MMIO")
    set(apic_says "interrupts are sent and ended through the APIC's memory-mapped registers")
  endif()
  vtr_qemu_test(NAME ${name} IMAGE hyperv_demo TIMEOUT 60
    ARGS --cpu ${cpu} --device hyperv-testdev
    EXPECT "${apic_says}" "timer by ${timer}, local APIC by ${apic}" "KVM leaves found, TSC frequency reported"
           ${hv_ok})
endforeach()
# The image as a Generation 2 VM's disk (decision 0204): a VHDX, on a SCSI controller.
vtr_qemu_test(NAME hyperv_vhdx_qemu IMAGE hyperv_demo TIMEOUT 60
  ARGS --cpu ${hv_all} --device hyperv-testdev --vhdx
  EXPECT "BdsDxe: starting Boot.*HARDDISK.*Scsi" ${hv_ok})
# KVM's own leaves hidden, as on a real Hyper-V: the frequency is Hyper-V's register's, and
# without the privilege to read it, no hypervisor's.
vtr_qemu_test(NAME hyperv_no_kvm_leaves_qemu IMAGE hyperv_demo TIMEOUT 60
  ARGS --cpu ${hv_all},kvm=off --device hyperv-testdev
  EXPECT "KVM leaves absent, TSC frequency reported" ${hv_ok})
vtr_qemu_test(NAME hyperv_no_frequencies_qemu IMAGE hyperv_demo TIMEOUT 60
  ARGS --cpu ${hv},kvm=off --device hyperv-testdev
  EXPECT "KVM leaves absent, TSC frequency not reported" ${hv_ok})

# The idle source's timer: left armed for a later deadline, and what must not be slept past.
vtr_uefi_image(NAME hyperv_timer_demo SOURCES demo/hyperv_timer_demo.cpp DEPS x86_64-uefi hyperv)
foreach(boot IN ITEMS "hyperv_timer_direct_qemu|${hv_all}|vector"
    "hyperv_timer_message_qemu|${hv}|message")
  string(REPLACE "|" ";" boot "${boot}")
  list(GET boot 0 name)
  list(GET boot 1 cpu)
  list(GET boot 2 timer)
  vtr_qemu_test(NAME ${name} IMAGE hyperv_timer_demo TIMEOUT 60 ARGS --cpu ${cpu}
    EXPECT "timer: by ${timer}" "timer: kept 1, nearer deadline met 1" "timer: early wake 1"
           "timer: early shot 1" "a new idle source starts unarmed 1, deadline met 1"
           "without a deadline it sleeps 1" "hyperv timer demo ok")
endforeach()

# Each missing part is refused by name.
foreach(refusal IN ITEMS
    "hyperv_absent_qemu|host|not running on Hyper-V"
    "hyperv_without_time_qemu|host,hv-vpindex|Hyper-V: no partition reference counter"
    "hyperv_without_vpindex_qemu|host,hv-time|Hyper-V: no virtual processor index"
    "hyperv_without_synic_qemu|host,hv-vpindex,hv-time|Hyper-V: no synthetic interrupt controller"
    "hyperv_without_stimer_qemu|host,hv-vpindex,hv-time,hv-synic|Hyper-V: no synthetic timers")
  string(REPLACE "|" ";" refusal "${refusal}")
  list(GET refusal 0 name)
  list(GET refusal 1 cpu)
  list(GET refusal 2 says)
  vtr_qemu_test(NAME ${name} IMAGE hyperv_demo TIMEOUT 60
    ARGS --cpu ${cpu} --expect-status 35 --forbid "hyperv demo ok"
    EXPECT "hyperv refused: ${says}")
endforeach()
# No timer at all: the boot panics, naming the CPU's lack and the hypervisor's.
vtr_qemu_test(NAME hyperv_no_timer_qemu IMAGE hyperv_demo TIMEOUT 60
  ARGS --cpu host,${no_apic_features} --expect-status 35
  EXPECT "vtr: no timer: CPU lacks x2APIC; not running on Hyper-V")
vtr_qemu_test(NAME hyperv_no_timer_stimer_qemu IMAGE hyperv_demo TIMEOUT 60
  ARGS --cpu host,hv-vpindex,hv-time,hv-synic,-tsc-deadline --expect-status 35
  EXPECT "vtr: no timer: CPU lacks the TSC-deadline timer; Hyper-V: no synthetic timers")
# An image without hal/hyperv panics on either missing feature, whatever the hypervisor has.
vtr_qemu_test(NAME no_x2apic_qemu IMAGE tick_demo TIMEOUT 60
  ARGS --cpu ${hv_all},-x2apic --expect-status 35 EXPECT "CPU lacks x2APIC")
vtr_qemu_test(NAME no_tsc_deadline_qemu IMAGE tick_demo TIMEOUT 60
  ARGS --cpu ${hv_all},-tsc-deadline --expect-status 35
  EXPECT "CPU lacks the TSC-deadline timer")
# That panic comes while the firmware's code may not execute: it ends the machine by halting,
# where a call to ResetSystem would fault, and panic, without end. Hyper-V showed it.
vtr_qemu_test(NAME no_x2apic_halts_qemu IMAGE tick_demo TIMEOUT 60
  ARGS --cpu ${hv_all},-x2apic --halts EXPECT "CPU lacks x2APIC" "vtr: finished with status 1")

# VMBus, on QEMU's bus and its one device.
vtr_uefi_image(NAME hyperv_vmbus_demo SOURCES demo/hyperv_vmbus_demo.cpp
  DEPS x86_64-uefi hyperv allocators buffer)
set(vmbus --device vmbus-bridge --device hv-balloon)
vtr_qemu_test(NAME hyperv_vmbus_qemu IMAGE hyperv_vmbus_demo TIMEOUT 60
  ARGS --cpu ${hv} ${vmbus}
  EXPECT "vmbus: version 4.0, dynamic memory offered" "vmbus: 1 pages shared and taken back"
         "vmbus: 100 pages shared and taken back"
         "vmbus: dynamic memory 9.9 -> 0, 2.0 -> 1, capabilities -> 7"
         "vmbus: unloaded: yes" "vmbus demo ok")
# The host has a SynIC and no VMBus; and a bus with no device on it.
vtr_qemu_test(NAME hyperv_vmbus_absent_qemu IMAGE hyperv_vmbus_demo TIMEOUT 60
  ARGS --cpu ${hv} --expect-status 35 --forbid "vmbus demo ok"
  EXPECT "vmbus refused: VMBus: the host has none")
vtr_qemu_test(NAME hyperv_vmbus_no_device_qemu IMAGE hyperv_vmbus_demo TIMEOUT 60
  ARGS --cpu ${hv} --device vmbus-bridge --expect-status 35 --forbid "vmbus demo ok"
  EXPECT "vmbus: version 4.0, dynamic memory not offered")
# The image code of hal/hyperv's usage guide: on this bus, and on a machine without Hyper-V.
vtr_uefi_image(NAME guides_hyperv_demo SOURCES demo/guides_hyperv_demo.cpp
  ${CMAKE_CURRENT_LIST_DIR}/../../hal/hyperv/examples/hyperv_machine.cpp DEPS x86_64-uefi hyperv)
vtr_qemu_test(NAME guides_hyperv_qemu IMAGE guides_hyperv_demo TIMEOUT 60
  ARGS --cpu ${hv} ${vmbus}
  EXPECT "no diary: the host offers no time" "guides hyperv demo ended")
vtr_qemu_test(NAME guides_hyperv_absent_qemu IMAGE guides_hyperv_demo TIMEOUT 60 ARGS --cpu host
  EXPECT "no diary: not running on Hyper-V .no Hv#1 interface." "guides hyperv demo ended")
# The devices only a real host has (tools/hyperv boots it there).
vtr_uefi_image(NAME hyperv_devices_demo SOURCES demo/hyperv_devices_demo.cpp
  DEPS x86_64-uefi hyperv allocators buffer)
# The firmware's framebuffer, on QEMU's VGA here.
vtr_uefi_image(NAME hyperv_display_demo SOURCES demo/hyperv_display_demo.cpp
  DEPS x86_64-uefi hyperv allocators text-grid)
target_link_libraries(hyperv_display_demo PRIVATE vtr::platform-display)
vtr_qemu_test(NAME hyperv_display_qemu IMAGE hyperv_display_demo TIMEOUT 60
  ARGS --cpu ${hv},${no_apic_features} ${vmbus} --device VGA,xres=1024,yres=768
  EXPECT "display: 1024x768, .*write-combining" "vmbus: version 4.0"
         "drawn beside the VMBus: 0 of 786432 pixels differ" "hyperv display demo ok")
# reset_demo for such a host, whose CPU has no x2APIC. There Hyper-V's log shows each reset;
# hv_run.py's console ends with the first boot.
vtr_uefi_image(NAME hyperv_reset_demo SOURCES demo/reset_demo.cpp DEPS x86_64-uefi hyperv)
target_compile_definitions(hyperv_reset_demo PRIVATE VTR_DEMO_HYPERV)
vtr_qemu_test(NAME hyperv_reset_qemu IMAGE hyperv_reset_demo TIMEOUT 60
  ARGS --cpu ${hv},-x2apic --expect-status 0 --forbid "finished with status"
  EXPECT "reset demo: resetting")
# cached_ram_demo for such a host, which puts RAM up to just below 4 GiB.
vtr_uefi_image(NAME hyperv_cached_ram_demo SOURCES demo/cached_ram_demo.cpp
  DEPS x86_64-uefi hyperv)
target_compile_definitions(hyperv_cached_ram_demo PRIVATE VTR_DEMO_HYPERV)
vtr_qemu_test(NAME hyperv_cached_ram_qemu IMAGE hyperv_cached_ram_demo TIMEOUT 60
  ARGS --machine pc --memory 3500 --cpu ${hv},${no_apic_features}
  EXPECT "pages of RAM, 0 of them uncached" "cached ram demo ok")

if(VTR_MAX_CORES GREATER 1)
  vtr_uefi_image(NAME hyperv_smp_demo SOURCES demo/hyperv_smp_demo.cpp DEPS x86_64-uefi hyperv)
  foreach(boot IN ITEMS "hyperv_smp_qemu|${hv_all}" "hyperv_smp_message_qemu|${hv}"
      "hyperv_smp_no_apic_features_qemu|${hv_all},${no_apic_features}"
      "hyperv_smp_apic_msrs_qemu|${hv_all},${no_apic_features},hv-vapic")
    string(REPLACE "|" ";" boot "${boot}")
    list(GET boot 0 name)
    list(GET boot 1 cpu)
    vtr_qemu_test(NAME ${name} IMAGE hyperv_smp_demo TIMEOUT 60 ARGS --cpu ${cpu} --smp 4
      EXPECT "hyperv smp: 4 of 4 cores started" "core 3 is vp 3, 20 of 20 sleeps, 20 of 20 bells"
             "hyperv smp ok")
  endforeach()
  # A device's MSI on each core. With APIC ids over 255 it needs KVM's extended destination
  # ids, which KVM's feature leaf reports; hv-* properties move that leaf.
  vtr_uefi_image(NAME msi_cores_demo SOURCES demo/msi_cores_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME msi_cores_qemu IMAGE msi_cores_demo TIMEOUT 60 ARGS --smp 4 --device edu
    EXPECT "core 3, APIC id 3: 20 of 20 taken, 20 in all" "msi cores ok")
  foreach(boot IN ITEMS "msi_far_cores_qemu|host" "msi_far_cores_hv_qemu|${hv_all}")
    string(REPLACE "|" ";" boot "${boot}")
    list(GET boot 0 name)
    list(GET boot 1 cpu)
    vtr_qemu_test(NAME ${name} IMAGE msi_cores_demo TIMEOUT 60
      ARGS --cpu ${cpu} --smp 4 --far-cores named --device edu
      EXPECT "core 1, APIC id 257: 20 of 20 taken, 20 in all"
             "core 3, APIC id 771: 20 of 20 taken, 20 in all" "msi cores ok")
  endforeach()
  # Without them no MSI can name such a core: it panics as it starts.
  vtr_qemu_test(NAME msi_far_cores_refused_qemu IMAGE msi_cores_demo TIMEOUT 60
    ARGS --cpu ${hv_all} --smp 4 --far-cores unnamed --device edu --expect-status 35
    EXPECT "vtr panic: APIC id above 255 cannot be named in an MSI")
  # A channel on another core than the bus's.
  vtr_uefi_image(NAME hyperv_vmbus_smp_demo SOURCES demo/hyperv_vmbus_smp_demo.cpp
    DEPS x86_64-uefi hyperv allocators buffer)
  vtr_qemu_test(NAME hyperv_vmbus_smp_qemu IMAGE hyperv_vmbus_smp_demo TIMEOUT 60
    ARGS --cpu ${hv} --smp 2 ${vmbus}
    EXPECT "vmbus: dynamic memory 9.9 -> 0, 2.0 -> 1, capabilities -> 7"
           "vmbus smp: the channel on vp 1, [1-9][0-9]* interrupts there" "vmbus smp ok")
endif()

# An image that does not select hal/hyperv links none of it, nor the memory-mapped APIC.
if(VTR_BUILD_TESTS)
  add_test(NAME hyperv_footprint_absent COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:tick_demo>
    --forbid "vtr::hyperv::" --forbid "setup_local_apic_without_timer" --forbid "xapic_enabled")
  set_tests_properties(hyperv_footprint_absent PROPERTIES
    LABELS "footprint;build-target:tick_demo")
endif()
