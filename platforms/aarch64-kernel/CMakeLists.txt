cmake_minimum_required(VERSION 3.28)
project(vtr-aarch64-kernel VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The kernel-image composition root (decision 0050): entered by a board's firmware as a
# Linux kernel is (the arm64 Image header, the tree in x0); the machine is hal/aarch64,
# the description devicetree (board.hpp), the BCM2835-family and Cadence blocks the
# drivers in hal/bcm2835 and hal/cadence. QEMU's raspi3b, raspi4b, virt and xlnx-zcu102.
set(kernel_deps core random time coro executor allocators buffer pci machine devicetree regs
  aarch64 bcm2835 cadence phy unwind throw-trace)
if(VTR_FREESTANDING AND VTR_FREESTANDING_PROFILE STREQUAL "aarch64-kernel")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  set(VTR_KERNEL_LINKER_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/kernel.ld CACHE INTERNAL "")
  set(runtime ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/runtime.cpp)
  vtr_library(NAME aarch64-kernel KIND platform DEPS ${kernel_deps}
    SOURCES src/entry.cpp src/board.cpp src/smp.cpp src/pci.cpp ${runtime}
            ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/trace.cpp
            ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/frame_names.cpp)
  set_source_files_properties(${runtime} PROPERTIES COMPILE_OPTIONS -fno-builtin)

  # The QEMU machines' trees (QEMU makes none for raspi3b, raspi4b or xlnx-zcu102).
  foreach(b IN ITEMS raspi3b raspi4b zcu102)
    vtr_dtb(NAME ${b} SOURCE ${CMAKE_CURRENT_LIST_DIR}/dts/${b}.dts)
  endforeach()
  set(raspi3b --machine raspi3b --dtb ${VTR_DTB_raspi3b})
  set(raspi4b --machine raspi4b --dtb ${VTR_DTB_raspi4b})
  set(zcu102 --machine xlnx-zcu102 --dtb ${VTR_DTB_zcu102})
  set(virt --machine virt)
  set(VTR_KERNEL_DEFAULT_ARGS ${raspi3b} CACHE INTERNAL "")
  # What a test on the default board needs built besides its image (vtr_qemu_test).
  set(VTR_KERNEL_DEFAULT_TARGETS raspi3b_dtb CACHE INTERNAL "")

  # The board validation image (phase 13b): what each machine is, read from the CPU, the
  # tree and the firmware. The same image on every machine.
  vtr_kernel_image(NAME kernel_validate SOURCES demo/validate.cpp DEPS aarch64-kernel)
  set(validated "vtr: AArch64 kernel-image platform" "MIDR_EL1 0x" "ID_AA64PFR0_EL1 0x"
    "CNTFRQ_EL0 [0-9]+ Hz" "memory: 0x" "validation ok"
    # The name table that kernel_names.py appends lies in the image's pages (entry.cpp).
    "its name table 0x[0-9a-f]+ to 0x[0-9a-f]+: inside the image")
  vtr_qemu_test(NAME kernel_validate_raspi3b_qemu IMAGE kernel_validate TIMEOUT 60
    ARGS ${raspi3b} EXPECT ${validated} "entered at EL2, running at EL1"
    "compatible: raspberrypi,3-model-b" "interrupts: BCM2836 local .0x40000000. and BCM2835 .0x3f00b200."
    "board revision 0xa02082" "firmware: ARM memory 0x0.0x3c000000" "firmware: MAC [0-9a-f]{2}(:[0-9a-f]{2}){5}"
    "SD: SDHCI 0x3f300000 version 0x" "USB: DWC2 0x3f980000 id 0x4f54")
  vtr_qemu_test(NAME kernel_validate_raspi4b_qemu IMAGE kernel_validate TIMEOUT 60
    ARGS ${raspi4b} EXPECT ${validated} "entered at EL2, running at EL1"
    "compatible: raspberrypi,4-model-b" "interrupts: GICv2 .0xff841000" "board revision 0xb03115")
  # virt with root ports (one empty) and a device behind one: the PCIe link state.
  vtr_qemu_test(NAME kernel_validate_virt_qemu IMAGE kernel_validate TIMEOUT 60
    ARGS ${virt} --device pcie-root-port,id=rp1,chassis=1,slot=1,addr=1
    --device e1000e,bus=rp1 --device pcie-root-port,id=rp2,chassis=2,slot=2,addr=2
    EXPECT ${validated} "compatible: linux,dummy-virt" "interrupts: GICv2 .0x8000000"
    "pci link: 00:01.0 [0-9]+ MT/s x[0-9]+ of [0-9]+ MT/s x[0-9]+, active"
    "pci link: 00:02.0 .*, down" "pci link: 01:00.0 [0-9]+ MT/s x[0-9]+"
    "pci: ECAM 0x4010000000, 4 function.s., 2 bridge.s., buses 0-2[^,0-9]")
  vtr_qemu_test(NAME kernel_validate_zcu102_qemu IMAGE kernel_validate TIMEOUT 60
    ARGS ${zcu102} EXPECT ${validated} "compatible: xlnx,zynqmp-zcu102" "console: Cadence"
    "interrupts: GICv2 .0xf9010000"
    "ethernet: Cadence GEM at 0xff0b0000, module 0x40070106"
    "ethernet: PHY at 23, ID 0x01410cc2 .OUI 0x005043 model 0x0c rev 2., link up 1000 Mb/s full duplex"
    "entropy: rng-seed, 32 bytes")
  # A console that nobody reads, as console_stall_qemu, on the Cadence UART: QEMU's PL011
  # and mini UART hold the CPU in the write, so the other machines cannot show it.
  vtr_kernel_image(NAME kernel_console_stall_demo
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/console_stall_demo.cpp
    DEPS aarch64-kernel)
  vtr_qemu_test(NAME kernel_console_stall_zcu102_qemu IMAGE kernel_console_stall_demo TIMEOUT 60
    ARGS ${zcu102} --pause-after "nobody reads now" --pause-seconds 8 --expect-status 35
    --forbid "FAILED" EXPECT "vtr: console: [0-9]+ characters lost" "console stall: ok")

  # The memory providers' contracts, and the page sizes that map the memory, on each machine.
  vtr_kernel_image(NAME kernel_paging_demo
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/paging_demo.cpp DEPS aarch64-kernel)
  foreach(m IN ITEMS raspi3b raspi4b virt zcu102)
    vtr_qemu_test(NAME kernel_paging_${m}_qemu IMAGE kernel_paging_demo TIMEOUT 60
      ARGS ${${m}} EXPECT "paging demo ok")
  endforeach()
  # The general heap under churn, and the page tables after it. Not on raspi4b, where QEMU has
  # no entropy source: the heap's keys are drawn from one or it panics.
  vtr_kernel_image(NAME kernel_gheap_demo
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/gheap_demo.cpp DEPS aarch64-kernel gheap)
  foreach(m IN ITEMS raspi3b virt zcu102)
    vtr_qemu_test(NAME kernel_gheap_${m}_qemu IMAGE kernel_gheap_demo TIMEOUT 60
      ARGS ${${m}} EXPECT "gheap demo ok")
  endforeach()

  # Every core (decision 0037): by the spin table on raspi3b and raspi4b (entered at EL2),
  # by PSCI on virt (HVC) and xlnx-zcu102 (SMC). The shared SMP demo (each core's executor,
  # timer and self-interrupts at once; the doorbell between two cores: an SGI on a GIC, a
  # BCM2836 mailbox on raspi3b) and the coherent-memory test on all four cores.
  set(smp_demo ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/smp_demo.cpp)
  vtr_kernel_image(NAME kernel_smp_demo SOURCES ${smp_demo} DEPS aarch64-kernel)
  vtr_kernel_image(NAME kernel_doorbell_demo SOURCES ${smp_demo} DEPS aarch64-kernel sync)
  target_compile_definitions(kernel_doorbell_demo PRIVATE VTR_SMP_DOORBELL)
  vtr_kernel_image(NAME kernel_coherence_demo SOURCES demo/coherence_demo.cpp DEPS aarch64-kernel)
  foreach(m IN ITEMS raspi3b raspi4b virt zcu102)
    set(args ${${m}})
    if(m STREQUAL "virt")
      list(APPEND args --smp 4) # virt's cores are -smp's; the boards' are fixed at four
    endif()
    vtr_qemu_test(NAME kernel_smp_${m}_qemu IMAGE kernel_smp_demo TIMEOUT 120
      ARGS ${args} EXPECT "smp: 4 of 4 cores started" "core 3: id [0-9]+, 20 of 20 handoffs"
      "smp demo ok")
    vtr_qemu_test(NAME kernel_doorbell_${m}_qemu IMAGE kernel_doorbell_demo TIMEOUT 120
      ARGS ${args} EXPECT "smp doorbell: 2000 and 2000 of 2000 messages" "smp doorbell ok")
    vtr_qemu_test(NAME kernel_coherence_${m}_qemu IMAGE kernel_coherence_demo TIMEOUT 120
      ARGS ${args} EXPECT "coherence: 4 of 4 cores started"
      "atomic 80000 and locked 80000 of 80000, 300 rounds, 0 mismatches" "coherence ok")
  endforeach()
  # The PSCI machines with EL2 (virtualization=on): PSCI starts each core at EL2, which
  # the secondary entry brings to EL1 as the boot core's does (P13B-2).
  vtr_qemu_test(NAME kernel_smp_virt_el2_qemu IMAGE kernel_smp_demo TIMEOUT 120
    ARGS --machine virt-el2 --smp 4 EXPECT "entered at EL2, running at EL1"
    "smp: 4 of 4 cores started" "core 3: id [0-9]+, 20 of 20 handoffs" "smp demo ok")
  vtr_qemu_test(NAME kernel_smp_zcu102_el2_qemu IMAGE kernel_smp_demo TIMEOUT 120
    ARGS --machine xlnx-zcu102-el2 --dtb ${VTR_DTB_zcu102} EXPECT "entered at EL2, running at EL1"
    "smp: 4 of 4 cores started" "core 3: id [0-9]+, 20 of 20 handoffs" "smp demo ok")

  # The BCM2835 drivers on raspi3b: interrupts through both controllers, the system timer,
  # the firmware's property channel, the RNG as the entropy source, the PM block.
  vtr_kernel_image(NAME kernel_bcm_demo SOURCES demo/bcm_demo.cpp DEPS aarch64-kernel)
  vtr_qemu_test(NAME kernel_bcm_raspi3b_qemu IMAGE kernel_bcm_demo TIMEOUT 60
    ARGS ${raspi3b} EXPECT "system timer: 5 of 5 matches by interrupt"
    "generic timer: woke [0-9]+ times" "entropy: bcm2835-rng, 64 bytes" "bcm demo ok")
  # The BCM2837's SoC blocks (phase 13f): board detection, GPIO, CPRMAN, the thermal
  # sensor, the firmware's clocks, power and throttling, and the framebuffer, whose
  # quadrants (red, green / blue, white) are checked in a screendump.
  vtr_kernel_image(NAME kernel_soc_demo SOURCES demo/soc_demo.cpp DEPS aarch64-kernel)
  target_compile_definitions(kernel_soc_demo PRIVATE VTR_SOC_DEMO_SCREEN)
  vtr_qemu_test(NAME kernel_soc_raspi3b_qemu IMAGE kernel_soc_demo TIMEOUT 60
    ARGS ${raspi3b} --screendump-after "ready for a screendump"
    --pixel 10,10,ff0000 --pixel 630,10,00ff00 --pixel 10,470,0000ff --pixel 630,470,ffffff
    EXPECT "board: Raspberry Pi 3 Model B, BCM2837, 1024 MB, revision 0xa02082"
    "the tree names the board and names the SoC; MIDR part 0xd03 matches"
    "running on the board it was built for" "gpio: pin 17"
    "cprman: crystal 19200000 Hz, PLLD [0-9]+ Hz, PLLD per [0-9]+ Hz, UART 4[78][0-9]{6} Hz"
    "cprman: GP0 at 1010526 Hz" "thermal: sensor 25.17[0-9] C"
    "firmware 25.000 C, limit 99.000 C, throttled 0x0" "firmware power: USB domain on"
    "framebuffer: 640x480, 32 bits, pitch 2560" "framebuffer: drawn and read back"
    "soc demo ok")
  # The BCM2837's buses (phase 13f): BSC1 with QEMU's at24c-eeprom on its bus (i2c-bus.1:
  # QEMU names BSC0's bus i2c-bus.0) and the legacy DMA engine through dma-ranges.
  vtr_kernel_image(NAME kernel_bus_demo SOURCES demo/bus_demo.cpp
    DEPS aarch64-kernel bcm2835 i2c machine pools)
  vtr_qemu_test(NAME kernel_bus_raspi3b_qemu IMAGE kernel_bus_demo TIMEOUT 60
    ARGS ${raspi3b} --device at24c-eeprom,bus=i2c-bus.1,address=0x50,rom-size=256
    EXPECT "i2c: BSC1, core clock 250000000 Hz" "i2c: 0x60 absent: nack_address"
    "i2c: at24c at 0x50: 8 bytes written at 0x10 and read back"
    "i2c: 1 repeated STARTs became STOP and START"
    "dma: channel 4 of mask 0x7f35, bus address of RAM 0xc0000000, full"
    "dma: 256 bytes copied in one control block"
    "dma: 3072 bytes copied in a chain of 3 control blocks" "bus demo ok")
  # The same with their interrupts on, and SPI0 with a flash on its bus (QEMU completes a
  # transfer before SPI0's driver has to wait, so its line is not in this test).
  vtr_kernel_image(NAME kernel_bus_irq_demo SOURCES demo/bus_irq_demo.cpp
    DEPS aarch64-kernel bcm2835 i2c spi machine pools)
  vtr_qemu_test(NAME kernel_bus_irq_raspi3b_qemu IMAGE kernel_bus_irq_demo TIMEOUT 60
    ARGS ${raspi3b} --device at24c-eeprom,bus=i2c-bus.1,address=0x50,rom-size=256
    --device w25q80,bus=spi
    EXPECT "i2c: an EEPROM page written and read back, and the line fired"
    "spi: flash identity ef 50 14" # QEMU's w25q80 (hw/block/m25p80.c)
    "dma: 3072 bytes copied in 3 control blocks, and the line fired" "bus irq demo ok")
  # USB (phase 13b, decision 0070): the DWC2 host with QEMU's usb-net on its root port,
  # enumerated and brought up as CDC-ECM; an ARP exchange with the user network's
  # gateway proves both bulk directions, the DMA through dma-ranges and the interrupt.
  vtr_kernel_image(NAME kernel_usb_demo SOURCES demo/usb_demo.cpp
    DEPS aarch64-kernel dwc2 usb pools)
  vtr_qemu_test(NAME kernel_usb_raspi3b_qemu IMAGE kernel_usb_demo TIMEOUT 120
    # port=1: on the root port itself (QEMU chains a usb-hub in front of a device that
    # would take the bus's last free port unless the port is named).
    ARGS ${raspi3b} --netdev user,id=n0 --device usb-net,netdev=n0,port=1
    EXPECT "usb: DWC2 host, 8 channels, bus address of RAM 0xc0000000"
    "usb: device 0525:a4a2 at address 1, full speed, 2 configurations"
    "usb: ECM configuration 1, MAC [0-9a-f]{2}(:[0-9a-f]{2}){5}, MTU 1500"
    "usb: caught a refused frame and a refused receive"
    "usb: ARP reply from 10.0.2.2 at [0-9a-f]{2}(:[0-9a-f]{2}){5}" "usb demo ok")
  # A boot keyboard on the root port and behind a hub, typed on through the monitor, with a
  # driver that has split transactions (decision 0231). QEMU's hub is full speed: none is made.
  # Behind the hub another device comes first, as the board's own Ethernet does on a Pi 3B.
  vtr_kernel_image(NAME kernel_usb_kbd_demo SOURCES demo/usb_demo.cpp
    DEPS aarch64-kernel bcm2835 dwc2 usb pools)
  target_compile_definitions(kernel_usb_kbd_demo PRIVATE VTR_USB_DEMO_KBD)
  set(usb_typing --monitor --input "\\x01csendkey v\\nsendkey t\\nsendkey r\\n\\x01c"
    --input-after "usb: keyboard ready for keys")
  vtr_qemu_test(NAME kernel_usb_kbd_raspi3b_qemu IMAGE kernel_usb_kbd_demo TIMEOUT 120
    ARGS ${raspi3b} --device usb-kbd,port=1 ${usb_typing}
    EXPECT "usb: device 0627:0001 at address 1" "usb: typed 'vtr'" "usb demo ok")
  vtr_qemu_test(NAME kernel_usb_kbd_hub_raspi3b_qemu IMAGE kernel_usb_kbd_demo TIMEOUT 120
    ARGS ${raspi3b} --device usb-hub,port=1 --device usb-tablet,port=1.1
    --device usb-kbd,port=1.3 ${usb_typing}
    EXPECT "usb: power domain on" "usb: device 0409:55aa at address 1, full speed"
    "usb: device 0627:0001 at address 2, full speed"
    "usb: device 0627:0001 at address 4, full speed" "usb: typed 'vtr'"
    "usb: 0 packets by split transactions" "usb demo ok")
  # Hot-plug on a hub's ports: a second keyboard added on port 3, the first taken away.
  vtr_kernel_image(NAME kernel_usb_hotplug_demo SOURCES demo/usb_demo.cpp
    DEPS aarch64-kernel bcm2835 dwc2 usb pools)
  target_compile_definitions(kernel_usb_hotplug_demo PRIVATE VTR_USB_DEMO_KBD VTR_USB_DEMO_HOTPLUG)
  vtr_qemu_test(NAME kernel_usb_hotplug_raspi3b_qemu IMAGE kernel_usb_hotplug_demo TIMEOUT 120
    ARGS ${raspi3b} --device usb-hub,port=1 --device usb-kbd,id=first,port=1.1 --monitor
    --input "\\x01cdevice_add usb-kbd,id=second,port=1.3\\ndevice_del first\\n\\x01c"
    --input-after "usb: hub watched, 1 devices"
    EXPECT "usb: hub port 1: connected" "usb: hub port 3: connected" "usb: hub port 1: disconnected"
    "usb: hot-plug: 1 came, 1 went, 0 read errors, from the status-change endpoint" "usb demo ok")
  # A USB stick (decision 0232) on the root port and behind a hub: blocks, FAT and exFAT, and
  # what the last block holds in QEMU's file afterwards. A stick pulled out during a transfer is
  # not tried here: QEMU's DWC2 model stops on an assertion when the device it is about to ask
  # again is gone.
  vtr_kernel_image(NAME kernel_usb_storage_demo SOURCES demo/usb_demo.cpp
    DEPS aarch64-kernel bcm2835 dwc2 usb pools block fat exfat)
  target_compile_definitions(kernel_usb_storage_demo PRIVATE VTR_USB_DEMO_KBD VTR_USB_DEMO_STORAGE)
  set(stick_file --drive "if=none,id=d0,format=raw,file={tmp}/disk.img" --blank-disk)
  # The demo writes only to a stick that carries the mark
  # (vtr/block/testing/overwrite_mark.hpp's, the same text), and puts it back.
  set(stick_mark --disk-text "0=vtr: overwrite this disk")
  set(stick_marked ${stick_mark} --disk-holds "0=vtr: overwrite this disk")
  set(stick_checked "64 KiB at block [0-9]+ and the last block, [0-9]+: written and read back"
    "FAT on the stick: a file written, mounted again and read, the check clean"
    "exFAT on the stick: a file written, mounted again and read, the check clean"
    "the stick is marked again" "blocks read, [0-9]+ written, 0 recoveries")
  vtr_qemu_test(NAME kernel_usb_storage_raspi3b_qemu IMAGE kernel_usb_storage_demo TIMEOUT 120
    ARGS ${raspi3b} ${stick_file} 64 ${stick_marked} --device usb-storage,drive=d0,port=1
    --disk-holds "67108352=vtr: the last block"
    EXPECT "usb: stick 'QEMU' 'QEMU HARDDISK', unit 0 of 1, 131072 blocks of 512 bytes, writable"
    ${stick_checked} "usb demo ok")
  vtr_qemu_test(NAME kernel_usb_storage_hub_raspi3b_qemu IMAGE kernel_usb_storage_demo TIMEOUT 120
    ARGS ${raspi3b} ${stick_file} 64 ${stick_marked} --device usb-hub,port=1
    --device usb-tablet,port=1.1
    --device usb-storage,drive=d0,port=1.2 --disk-holds "67108352=vtr: the last block"
    EXPECT "usb: device 46f4:0001 at address 3, full speed" ${stick_checked} "usb demo ok")
  # The console UART's interrupt through bind_irq: a GIC SPI on raspi4b, virt and
  # xlnx-zcu102, a BCM2835 line on raspi3b. The PL011 as an interrupt-driven byte stream
  # (hal/arm pl011_stream.hpp) in loopback; then a line typed on the host read through the
  # receive interrupt (the Cadence UART's on xlnx-zcu102). QEMU's raspi4b wires no
  # system-timer line to the GIC, so the UARTs are its wired-interrupt test.
  vtr_kernel_image(NAME kernel_uart_demo SOURCES demo/uart_demo.cpp
    DEPS aarch64-kernel arm cadence pools)
  vtr_kernel_image(NAME kernel_uart_input_demo SOURCES demo/uart_demo.cpp
    DEPS aarch64-kernel arm cadence pools)
  target_compile_definitions(kernel_uart_input_demo PRIVATE VTR_UART_INPUT)
  # More than the FIFO holds, after a burst filled the receive ring (P13B-1): the host
  # types 600 bytes nobody reads until the ring is full, the guest writes 2000.
  vtr_kernel_image(NAME kernel_uart_bulk_demo SOURCES demo/uart_demo.cpp
    DEPS aarch64-kernel arm cadence pools)
  target_compile_definitions(kernel_uart_bulk_demo PRIVATE VTR_UART_BULK)
  string(REPEAT "p" 600 uart_burst)
  foreach(m IN ITEMS raspi3b raspi4b virt zcu102)
    if(NOT m STREQUAL "zcu102")
      vtr_qemu_test(NAME kernel_uart_${m}_qemu IMAGE kernel_uart_demo TIMEOUT 120
        ARGS ${${m}} EXPECT "uart: 64 of 64 round trips, 0 bad, end of file after the BREAK"
        "1 breaks, 0 errors, 0 overruns" "uart demo ok")
      vtr_qemu_test(NAME kernel_uart_bulk_${m}_qemu IMAGE kernel_uart_bulk_demo TIMEOUT 120
        ARGS ${${m}} --input "${uart_burst}\\n" --input-after "uart: ready for a burst"
        EXPECT "bulk 39 abcdefghijklmnopqrstuvwxyzabcdefghijklmno"
        "uart: bulk of 2000 bytes written after a full receive ring, all sent, 601 of 601 bytes read, 0 bad"
        "uart demo ok")
    endif()
    vtr_qemu_test(NAME kernel_uart_input_${m}_qemu IMAGE kernel_uart_input_demo TIMEOUT 120
      ARGS ${${m}} --input "typed on the host\\n" --input-after "uart: ready for a line"
      EXPECT "uart: received line 'typed on the host'" "uart demo ok")
  endforeach()

  # The Cadence GEM on QEMU's model (phase 13b): the packet contract with the PHY in
  # loopback over MDIO, frames by interrupt (GIC SPI 57), the rings wrapped.
  vtr_kernel_image(NAME kernel_gem_demo SOURCES demo/gem_demo.cpp
    DEPS aarch64-kernel cadence phy pools executor)
  vtr_qemu_test(NAME kernel_gem_zcu102_qemu IMAGE kernel_gem_demo TIMEOUT 120
    ARGS ${zcu102} EXPECT "PHY 23 ID 0x01410cc2, loopback" "contract identity: ok"
    "contract transmit: ok" "contract receive: ok" "contract cancel_receive: ok"
    "contract abandoned_receive: ok" "contract transmit_refuses: ok" "contract tagged_frame: ok"
    "gem: 67 frames around rings of 32"
    "gem: 40 frames sent at a ring of 32: 32 received in order, then one more after the restart"
    "gem: caught a refused frame and a receive after shutdown" "gem demo ok")

  # PCIe enumeration on virt (phase 13f, decision 0090): root ports, a PCIe-to-PCI bridge
  # with two functions, a PCI bridge, an empty root port, NVMe, a switch; every bus numbered
  # and every BAR placed from the host's ranges, the link of each port, the e1000e's
  # interrupt by INTx, MSI and MSI-X, a secondary bus reset and restore. The AER form
  # injects a correctable error at the switch's downstream port through the monitor.
  set(pci_topology
    --device pcie-root-port,id=rp1,chassis=1,slot=1,addr=1 --device e1000e,id=nic,bus=rp1
    --device pcie-root-port,id=rp2,chassis=2,slot=2,addr=2 --device pcie-pci-bridge,id=br,bus=rp2
    --device virtio-net-pci,bus=br,addr=1 --device e1000,bus=br,addr=2
    --device pcie-root-port,id=rp3,chassis=3,slot=3,addr=3
    --device pcie-root-port,id=rp4,chassis=4,slot=4,addr=4 --device nvme,bus=rp4,serial=vtr0
    --device pci-bridge,id=pb,chassis_nr=5,addr=5 --device virtio-rng-pci,bus=pb,addr=3
    --device pcie-root-port,id=rp6,chassis=6,slot=6,addr=6 --device x3130-upstream,id=up,bus=rp6
    --device xio3130-downstream,id=dn,bus=up,chassis=7,slot=0)
  vtr_kernel_image(NAME kernel_pci_demo SOURCES demo/pci_demo.cpp DEPS aarch64-kernel executor)
  vtr_qemu_test(NAME kernel_pci_virt_qemu IMAGE kernel_pci_demo TIMEOUT 120
    ARGS ${virt} ${pci_topology}
    EXPECT "pci: 15 functions, 9 bridges, buses 0-9, 0 unassigned, 0 dropped, 0 layout problems"
    "pci: 03:02.0 8086:100e" "pci: 06:03.0 1af4:" "pci: 08:00.0 104c:8233 class 060400 bridge"
    "pci link: 00:01.0 root port, [0-9]+ MT/s x[0-9]+ .up to [0-9]+ MT/s x[0-9]+., active"
    "pci link: 00:03.0 root port, .*, down" "pci link: 07:00.0 upstream port"
    "pci aer: reporting enabled on 10 functions, 9 with AER"
    "pci irq: INTx pin A at 00:01.0: raised" "pci irq: MSI: raised" "pci irq: MSI-X: raised"
    "pci reset: state 4 after 1[0-9][0-9] ms" "pci dma: identity, coherent" "pci demo ok")
  vtr_kernel_image(NAME kernel_pci_aer_demo SOURCES demo/pci_demo.cpp DEPS aarch64-kernel executor)
  target_compile_definitions(kernel_pci_aer_demo PRIVATE VTR_PCI_AER)
  vtr_qemu_test(NAME kernel_pci_aer_virt_qemu IMAGE kernel_pci_aer_demo TIMEOUT 120
    ARGS ${virt} ${pci_topology} --monitor
    --input "\\x01cpcie_aer_inject_error -c dn 0x1\\n\\x01c" --input-after "pci aer: ready"
    EXPECT "pci aer: root status 0x[0-9a-f]*[13579bdf], correctable error from 08:00.0"
    "pci aer: the source's correctable status 0x1" "pci aer: cleared" "pci demo ok")
  # Pay for use: an image that never asks for PCI links none of it.
  if(VTR_BUILD_TESTS)
    add_test(NAME kernel_pci_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:kernel_uart_demo>
      --forbid "vtr::pci::" --forbid "vtr::platform::pci_")
    add_test(NAME kernel_pci_demo_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:kernel_pci_demo>
      --require "vtr::pci::assigner" --require "vtr::platform::pci_config")
    set_tests_properties(kernel_pci_footprint PROPERTIES
      LABELS "footprint;build-target:kernel_uart_demo")
    set_tests_properties(kernel_pci_demo_footprint PROPERTIES
      LABELS "footprint;build-target:kernel_pci_demo")
  endif()

  # A level-sensitive SPI whose handler masks it, opened by each wait on aarch64's own source.
  vtr_kernel_image(NAME kernel_level_spi_demo SOURCES demo/level_spi_demo.cpp
    DEPS aarch64-kernel arm executor)
  vtr_qemu_test(NAME kernel_level_spi_virt_qemu IMAGE kernel_level_spi_demo TIMEOUT 60
    ARGS ${virt} EXPECT "level spi demo: 4 of 4 alarms, [0-9]+ interrupts")

  # The board code of the usage guides of devicetree, pci, regs, xhci, arm and aarch64, booted:
  # their example files themselves, on virt. The test types what arm's barcode scanner sends: a
  # code with a wrong digit, then two good ones, three times: once the till says through its open
  # port that it may, since QEMU can keep what comes earlier for ever. The last example ends in
  # the report of a null pointer.
  set(guides ${CMAKE_CURRENT_LIST_DIR}/../../libraries/platform)
  set(hal_guides ${CMAKE_CURRENT_LIST_DIR}/../../hal)
  vtr_kernel_image(NAME kernel_guides_demo SOURCES demo/guides_demo.cpp
    ${guides}/devicetree/examples/devicetree_image.cpp ${guides}/pci/examples/pci_image.cpp
    ${guides}/regs/examples/regs_board.cpp ${hal_guides}/xhci/examples/xhci_board.cpp
    ${hal_guides}/aarch64/examples/aarch64_greenhouse.cpp
    ${hal_guides}/arm/examples/arm_scanner_virt.cpp
    DEPS aarch64-kernel aarch64 arm executor pci pools regs usb xhci)
  string(REPEAT "4006381333930\\n4006381333931\\n5901234123457\\n" 3 guides_scanned)
  vtr_qemu_test(NAME kernel_guides_virt_qemu IMAGE kernel_guides_demo TIMEOUT 60
    ARGS ${virt} --device pcie-root-port,id=rp1,chassis=1,slot=1,addr=1 --device e1000e,addr=5
    --device qemu-xhci,id=xhci,addr=6 --blank-disk 16
    --drive "if=none,id=stick,format=raw,file={tmp}/disk.img"
    --device usb-storage,drive=stick,bus=xhci.0,port=1
    --device usb-kbd,bus=xhci.0,port=2 --device usb-hub,bus=xhci.0,port=4
    --input "${guides_scanned}" --input-after "scan now"
    --expect-status 35
    EXPECT "guides: devicetree: memory at 0x40000000, [0-9]+ MiB"
    "guides: pci: a network card at 00:05.0" "Hello from wherever I am."
    "guides: usb: port 1, USB 3: 46f4:0001, a stick or a disk"
    "guides: usb: port 6, USB 2: 0627:0001, a keyboard"
    "guides: usb: port 8, USB 2: 0409:55aa, a hub"
    "guides: arm: sold 4006381333931" "guides: arm: sold 5901234123457" "guides demo ok"
    "second 1, timer interrupts: 1" "second 2, timer interrupts: 2"
    "second 3, timer interrupts: 3" "vtr: null pointer dereference"
    "vtr panic: unhandled exception"
    SYMBOLIZED "\\(interrupted\\) +watch\\(.*aarch64_greenhouse.cpp:21" " greenhouse\\(")
  # And of the guides of bcm2835 and the bus libraries, on raspi3b: the board's health, an
  # EEPROM on BSC1, a flash chip on SPI0, a keyboard on the USB port. The same three keys again
  # and again: the first ones come before the keyboard is ready.
  vtr_kernel_image(NAME kernel_guides_pi_demo SOURCES demo/guides_pi_demo.cpp
    ${guides}/i2c/examples/i2c_pi.cpp ${guides}/spi/examples/spi_pi.cpp
    ${guides}/gpio/examples/gpio_pi.cpp ${guides}/usb/examples/usb_pi.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../hal/bcm2835/examples/bcm2835_mast_pi.cpp
    DEPS aarch64-kernel aarch64 bcm2835 executor gpio i2c pools raspberry-pi spi usb)
  string(REPEAT "sendkey v\\nsendkey t\\nsendkey r\\n" 20 guides_typed)
  vtr_qemu_test(NAME kernel_guides_raspi3b_qemu IMAGE kernel_guides_pi_demo TIMEOUT 60
    ARGS ${raspi3b} --device at24c-eeprom,bus=i2c-bus.1,address=0x50,rom-size=256
    --device w25q80,bus=spi --device usb-kbd,port=1
    --monitor --input "\\x01c${guides_typed}\\x01c" --input-after "guides: usb: type now"
    EXPECT "bcm2835: Raspberry Pi 3 Model B, 1024 MB, 25 C"
    "bcm2835: the sensor says 25 C"
    "guides: i2c: start number 1" "guides: i2c: start number 2"
    "guides: spi: maker ef, kind 50, size 20" "guides: gpio: the lamp follows"
    "guides: usb: vtr was typed" "guides pi demo ok")
  # The image code of sdhci's usage guide, with a card of 4 MiB in the slot and without one.
  vtr_kernel_image(NAME kernel_guides_sd_demo SOURCES demo/guides_sd_demo.cpp
    ${hal_guides}/sdhci/examples/sdhci_pi.cpp DEPS aarch64-kernel aarch64 executor raspberry-pi sd)
  vtr_qemu_test(NAME kernel_guides_sd_qemu IMAGE kernel_guides_sd_demo TIMEOUT 60
    ARGS ${raspi3b} --sd-pattern 4
    EXPECT "QEMU!, serial number deadbeef: 4 MB, 4 wires, 25 MHz" "guides sd demo ok")
  vtr_qemu_test(NAME kernel_guides_no_sd_qemu IMAGE kernel_guides_sd_demo TIMEOUT 60
    ARGS ${raspi3b} --expect-status 35 EXPECT "no card answers: is one in")
  # The same guide's files on a card, which gets a file system only when it carries the mark.
  set(card_file --drive "if=sd,format=raw,file={tmp}/disk.img" --blank-disk)
  vtr_kernel_image(NAME kernel_guides_card_log_demo SOURCES demo/guides_card_log_demo.cpp
    ${hal_guides}/sdhci/examples/sdhci_log_pi.cpp
    DEPS aarch64-kernel aarch64 block executor fat raspberry-pi sd)
  vtr_qemu_test(NAME kernel_guides_card_log_qemu IMAGE kernel_guides_card_log_demo TIMEOUT 60
    ARGS ${raspi3b} ${card_file} 64 ${stick_mark}
    EXPECT "start 1 is on the card" "start 2 is on the card" "guides card log demo ok")
  vtr_qemu_test(NAME kernel_guides_strange_card_qemu IMAGE kernel_guides_card_log_demo TIMEOUT 60
    ARGS ${raspi3b} ${card_file} 64 --disk-text "0=somebody else's" --disk-unchanged
    --expect-status 35
    EXPECT "the card has no mark, and is left alone"
    "not on the card: this disk holds something that this program does not know")
  # usb's usage guide: a note that is typed behind a hub and kept on a stick there.
  vtr_kernel_image(NAME kernel_guides_note_demo SOURCES demo/guides_note_demo.cpp
    ${guides}/usb/examples/usb_note_pi.cpp
    DEPS aarch64-kernel aarch64 block executor fat pools raspberry-pi usb)
  string(REPEAT "sendkey m\\nsendkey i\\nsendkey l\\nsendkey k\\nsendkey ret\\nsendkey ret\\n" 5
    guides_note)
  vtr_qemu_test(NAME kernel_guides_note_qemu IMAGE kernel_guides_note_demo TIMEOUT 60
    ARGS ${raspi3b} ${stick_file} 64 ${stick_mark} --device usb-hub,port=1
    --device usb-kbd,port=1.3 --device usb-storage,drive=d0,port=1.4 --monitor
    --input "\\x01c${guides_note}sendkey b\\nsendkey y\\nsendkey e\\nsendkey ret\\n\\x01c"
    --input-after "guides: type now"
    EXPECT "saved" "the note: [milk]+" "guides note demo ok")
  # The image code of dwc2's usage guide: a hub, as a Pi 3B has, with a keyboard and a stick.
  vtr_kernel_image(NAME kernel_guides_usb_demo SOURCES demo/guides_usb_demo.cpp
    ${hal_guides}/dwc2/examples/dwc2_pi.cpp
    DEPS aarch64-kernel aarch64 executor pools raspberry-pi usb)
  vtr_qemu_test(NAME kernel_guides_usb_qemu IMAGE kernel_guides_usb_demo TIMEOUT 60
    ARGS ${raspi3b} ${stick_file} 64 --device usb-hub,port=1 --device usb-kbd,port=1.3
    --device usb-storage,drive=d0,port=1.4
    EXPECT "socket 3: 0627:0001, a keyboard" "socket 4: 46f4:0001, a stick or a disk"
    "guides usb demo ok")
  # The board code of raspberry-pi's usage guide: the card in the slot, and a line that is typed
  # on a keyboard behind a hub, "bye" and Enter, again and again until it was read.
  vtr_kernel_image(NAME kernel_guides_desk_demo SOURCES demo/guides_desk_demo.cpp
    ${hal_guides}/raspberry-pi/examples/raspberry_pi_desk.cpp
    DEPS aarch64-kernel aarch64 executor pools raspberry-pi sd usb)
  string(REPEAT "sendkey b\\nsendkey y\\nsendkey e\\nsendkey ret\\n" 20 guides_bye)
  vtr_qemu_test(NAME kernel_guides_desk_qemu IMAGE kernel_guides_desk_demo TIMEOUT 60
    ARGS ${raspi3b} --sd-pattern 4 --device usb-hub,port=1 --device usb-kbd,port=1.3
    --monitor --input "\\x01c${guides_bye}\\x01c" --input-after "the card: QEMU"
    EXPECT "the card: QEMU!, 4 MB" "typed: bye" "guides desk demo ok")
  # The same guide's whole device: a parcel counter that is used by its scanner and its screen.
  vtr_kernel_image(NAME parcel_counter_pi
    SOURCES ${hal_guides}/raspberry-pi/examples/parcel_counter_pi.cpp
    DEPS aarch64-kernel raspberry-pi)
  if(VTR_BUILD_TESTS)
    add_test(NAME kernel_parcel_counter_qemu COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/parcel_counter_test.py
      $<TARGET_FILE_DIR:parcel_counter_pi>/parcel_counter_pi.img --dtb ${VTR_DTB_raspi3b})
    set_tests_properties(kernel_parcel_counter_qemu PROPERTIES
      LABELS "qemu;build-target:parcel_counter_pi;build-target:raspi3b_dtb" TIMEOUT 60)
  endif()
  # The same guide's display for a scale at the serial port.
  vtr_kernel_image(NAME scale_display_pi
    SOURCES ${hal_guides}/raspberry-pi/examples/scale_display_pi.cpp
    DEPS aarch64-kernel raspberry-pi)
  if(VTR_BUILD_TESTS)
    add_test(NAME kernel_scale_display_qemu COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/scale_display_test.py
      $<TARGET_FILE_DIR:scale_display_pi>/scale_display_pi.img --dtb ${VTR_DTB_raspi3b})
    set_tests_properties(kernel_scale_display_qemu PROPERTIES
      LABELS "qemu;build-target:scale_display_pi;build-target:raspi3b_dtb" TIMEOUT 60)
  endif()
  # The same guide's network: an address from QEMU's DHCP server, and two web requests to a server
  # that answers one each (tests/library_server.py), over a USB network adapter (CDC-ECM, the only
  # one that QEMU has) beside the keyboard whose keys they come from.
  vtr_kernel_image(NAME kernel_guides_library_demo SOURCES demo/guides_library_demo.cpp
    ${hal_guides}/raspberry-pi/examples/raspberry_pi_library_pi.cpp
    DEPS aarch64-kernel aarch64 arena executor http net-config netstack pools raspberry-pi usb)
  set(guides_book "sendkey 1\\nsendkey 2\\nsendkey ret\\n")
  set(guides_books "${guides_book}sendkey 1\\nsendkey 3\\nsendkey ret\\nsendkey ret\\n")
  set(library_server ${CMAKE_CURRENT_LIST_DIR}/tests/library_server.py)
  vtr_qemu_test(NAME kernel_guides_library_qemu IMAGE kernel_guides_library_demo TIMEOUT 60
    ARGS ${raspi3b} --device usb-hub,port=1 --device usb-net,netdev=n0,port=1.1
    --device usb-kbd,port=1.3 --netdev
    "user,id=n0,guestfwd=tcp:10.0.2.100:80-cmd:${Python3_EXECUTABLE} ${library_server}"
    --monitor --input "\\x01c${guides_books}\\x01c" --input-after "the desk is open"
    EXPECT "the desk is open, at 10.0.2.15" "The Odyssey: in the hall, shelf 3"
    "the server knows nothing of /books/13" "guides library demo ok")
  # The board code of cadence's usage guide, on QEMU's own network of a router and a name server.
  vtr_kernel_image(NAME kernel_guides_cadence_demo SOURCES demo/guides_cadence_demo.cpp
    ${hal_guides}/cadence/examples/cadence_board.cpp
    DEPS aarch64-kernel aarch64 cadence ethernet executor pools)
  vtr_qemu_test(NAME kernel_guides_cadence_qemu IMAGE kernel_guides_cadence_demo TIMEOUT 60
    ARGS ${zcu102} --netdev user,id=n0
    EXPECT "10.0.2.2 is 52:55:0a:00:02:02" "10.0.2.3 is 52:55:0a:00:02:03" "2 machines")

  # An SD card behind sdhci-pci on virt (decision 0080): the controller's ADMA2 moves every
  # block, and the same checks as the Pi 3B's card (rpi_3b_sd_qemu) hold.
  vtr_kernel_image(NAME kernel_sd_pci_demo SOURCES demo/sd_pci_demo.cpp
    DEPS aarch64-kernel sdhci sd pools executor)
  vtr_qemu_test(NAME kernel_sd_pci_virt_qemu IMAGE kernel_sd_pci_demo TIMEOUT 120
    ARGS ${virt} --device sdhci-pci,id=sdhci,addr=4 --device sd-card,drive=sd0 --sd-pattern 4
    EXPECT "sd: SDHCI 1b36:0007 at 00:04.0" "sd: blocks read and checked: 337"
    "sd: write and read-back of 2 blocks ok"
    "sd: [0-9]+ requests by ADMA2, 0 by the port, 0 ADMA errors, 0 leases kept"
    "sd pci demo ok")
  if(VTR_BUILD_TESTS)
    add_test(NAME kernel_sd_pci_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:kernel_sd_pci_demo>
      --require "vtr::sdhci::adma2_engine<" --forbid "vtr::bcm2835::sdhost" --forbid "vtr::xhci::")
    set_tests_properties(kernel_sd_pci_footprint PROPERTIES
      LABELS "footprint;build-target:kernel_sd_pci_demo")
  endif()

  # xHCI on virt (phase 13f, decision 0091): qemu-xhci on the PCIe host (MSI-X), the USB
  # core and class drivers over hal/xhci. usb-net on a USB 2 port (ECM, ARP with the user
  # network's gateway) and usb-storage on a USB 3 port (enumerated at super speed); a
  # usb-kbd typed on through the monitor; usb-net behind a usb-hub.
  # QEMU's bus port n is xHCI port n for a USB 3 device and 4 + n for the others.
  set(xhci_bus --device qemu-xhci,id=xhci,addr=4)
  vtr_kernel_image(NAME kernel_xhci_demo SOURCES demo/xhci_demo.cpp
    DEPS aarch64-kernel xhci usb pools executor)
  vtr_qemu_test(NAME kernel_xhci_net_virt_qemu IMAGE kernel_xhci_demo TIMEOUT 120
    ARGS ${virt} ${xhci_bus} --netdev user,id=n0
    --device usb-net,netdev=n0,bus=xhci.0,port=2
    --blockdev driver=null-co,node-name=d0,size=16777216
    --device usb-storage,drive=d0,bus=xhci.0,port=1
    EXPECT "xhci: 1b36:000d at 00:04.0, 8 ports .4 USB 3., [0-9]+ slots, 32-byte contexts, 0 scratchpads, interrupts by MSI-X"
    "xhci: port 1: device 46f4:0001 class 00 at address 1 .slot [0-9]+., super speed, EP0 512 bytes"
    "xhci: port 6: device 0525:a4a2 class 02 at address 2 .slot [0-9]+., (high|full) speed, EP0 64 bytes"
    "xhci: ECM MAC [0-9a-f]{2}(:[0-9a-f]{2}){5}, MTU 1500"
    "xhci: caught a refused frame and a refused receive"
    "xhci: ARP reply from 10.0.2.2 at [0-9a-f]{2}(:[0-9a-f]{2}){5}"
    "xhci: usb-storage enumerated at super speed" "xhci demo ok")
  vtr_kernel_image(NAME kernel_xhci_kbd_demo SOURCES demo/xhci_demo.cpp
    DEPS aarch64-kernel xhci usb pools executor)
  target_compile_definitions(kernel_xhci_kbd_demo PRIVATE VTR_XHCI_KBD)
  vtr_qemu_test(NAME kernel_xhci_kbd_virt_qemu IMAGE kernel_xhci_kbd_demo TIMEOUT 120
    ARGS ${virt} ${xhci_bus} --device usb-kbd,bus=xhci.0,port=1 --monitor
    --input "\\x01csendkey v\\nsendkey t\\nsendkey r\\n\\x01c"
    --input-after "xhci: keyboard ready for keys"
    EXPECT "xhci: port 5: device 0627:0001 class 00 at address 1 .slot [0-9]+., high speed"
    "xhci: typed 'vtr'" "xhci demo ok")
  vtr_kernel_image(NAME kernel_xhci_hub_demo SOURCES demo/xhci_demo.cpp
    DEPS aarch64-kernel xhci usb pools executor)
  target_compile_definitions(kernel_xhci_hub_demo PRIVATE VTR_XHCI_HUB)
  vtr_qemu_test(NAME kernel_xhci_hub_virt_qemu IMAGE kernel_xhci_hub_demo TIMEOUT 120
    ARGS ${virt} ${xhci_bus} --netdev user,id=n0
    --device usb-hub,bus=xhci.0,port=1 --device usb-net,netdev=n0,bus=xhci.0,port=1.1
    EXPECT "xhci: port 5: device 0409:55aa class 09 at address 1"
    "xhci: hub with 8 ports on port 5" "xhci: behind hub port 1: xhci: port 5: device 0525:a4a2"
    "xhci: caught a refused frame and a refused receive"
    "xhci: ARP reply from 10.0.2.2" "xhci demo ok")
  # Hot-plug on the hub's ports: a usb-kbd there from the start, one added on port 3, and
  # the first exchanged for a usb-net.
  vtr_kernel_image(NAME kernel_xhci_hotplug_demo SOURCES demo/xhci_demo.cpp
    DEPS aarch64-kernel xhci usb pools executor)
  target_compile_definitions(kernel_xhci_hotplug_demo PRIVATE VTR_XHCI_HOTPLUG)
  vtr_qemu_test(NAME kernel_xhci_hotplug_virt_qemu IMAGE kernel_xhci_hotplug_demo TIMEOUT 120
    ARGS ${virt} ${xhci_bus} --netdev user,id=n0 --device usb-hub,bus=xhci.0,port=1
    --device usb-kbd,id=first,bus=xhci.0,port=1.1 --monitor
    --input "\\x01cdevice_add usb-kbd,id=second,bus=xhci.0,port=1.3\\ndevice_del first\\ndevice_add usb-net,netdev=n0,bus=xhci.0,port=1.1\\n\\x01c"
    --input-after "xhci: hub watched, port 1 in use"
    EXPECT "xhci: hub port 1: 0627:0001 connected" "xhci: hub port 3: 0627:0001 connected"
    "xhci: hub port 1: disconnected" "xhci: hub port 1: 0525:a4a2 connected"
    "xhci: ARP reply from 10.0.2.2"
    "xhci: hot-plug: 3 connected, 1 gone, 0 read errors, from the status-change endpoint"
    "xhci demo ok")
  # The same on the controller's root ports: a usb-kbd there from the start, then a stick is put
  # in and the keyboard pulled out.
  vtr_kernel_image(NAME kernel_xhci_watch_demo SOURCES demo/xhci_demo.cpp
    DEPS aarch64-kernel xhci usb pools executor block)
  target_compile_definitions(kernel_xhci_watch_demo PRIVATE VTR_XHCI_WATCH)
  vtr_qemu_test(NAME kernel_xhci_watch_virt_qemu IMAGE kernel_xhci_watch_demo TIMEOUT 120
    ARGS ${virt} ${xhci_bus} --device usb-kbd,id=first,bus=xhci.0,port=2
    --blockdev driver=null-co,node-name=d0,size=16777216,read-zeroes=on --monitor
    --input "\\x01cdevice_add usb-storage,drive=d0,bus=xhci.0,port=1\\ndevice_del first\\n\\x01c"
    --input-after "xhci: ports watched"
    EXPECT "xhci: port 6: 0627:0001 connected" "xhci: port 6: disconnected"
    "xhci: port 1: 46f4:0001 connected" "xhci: the stick's first block was read"
    "xhci: root watch: 2 tries, 2 connected, 1 gone, 0 failed" "xhci demo ok")
  # USB sticks (decision 0232): QEMU's usb-storage, with 512-byte and 4 KiB blocks, over 2 TiB,
  # write-protected, without a medium until the monitor puts one in, two logical units
  # (usb-bot), and one pulled out while it is read.
  vtr_kernel_image(NAME kernel_xhci_storage_demo SOURCES demo/xhci_demo.cpp
    DEPS aarch64-kernel xhci usb pools executor block fat exfat)
  target_compile_definitions(kernel_xhci_storage_demo PRIVATE VTR_XHCI_STORAGE)
  set(xhci_stick --device usb-storage,id=stick,drive=d0,bus=xhci.0,port=1)
  vtr_qemu_test(NAME kernel_xhci_storage_virt_qemu IMAGE kernel_xhci_storage_demo TIMEOUT 120
    ARGS ${virt} ${xhci_bus} ${stick_file} 64 ${stick_marked} ${xhci_stick}
    --disk-holds "67108352=vtr: the last block"
    EXPECT "xhci: port 1: device 46f4:0001 class 00 at address 1 .slot [0-9]+., super speed"
    "xhci: stick 'QEMU' 'QEMU HARDDISK', unit 0 of 1, 131072 blocks of 512 bytes, writable"
    ${stick_checked} "xhci demo ok")
  vtr_qemu_test(NAME kernel_xhci_storage_4k_virt_qemu IMAGE kernel_xhci_storage_demo TIMEOUT 120
    ARGS ${virt} ${xhci_bus} ${stick_file} 64 ${stick_marked}
    --device usb-storage,drive=d0,bus=xhci.0,port=1,logical_block_size=4096,physical_block_size=4096
    --disk-holds "67104768=vtr: the last block"
    EXPECT "unit 0 of 1, 16384 blocks of 4096 bytes, writable" ${stick_checked} "xhci demo ok")
  vtr_qemu_test(NAME kernel_xhci_storage_3tib_virt_qemu IMAGE kernel_xhci_storage_demo TIMEOUT 120
    ARGS ${virt} ${xhci_bus} ${stick_file} 3145728 ${stick_marked} ${xhci_stick}
    --disk-holds "3298534882816=vtr: the last block"
    EXPECT "unit 0 of 1, 6442450944 blocks of 512 bytes, writable" ${stick_checked} "xhci demo ok")
  vtr_qemu_test(NAME kernel_xhci_storage_readonly_virt_qemu IMAGE kernel_xhci_storage_demo TIMEOUT 120
    ARGS ${virt} ${xhci_bus} --blank-disk 16 ${stick_mark} --disk-unchanged
    --drive "if=none,id=d0,format=raw,readonly=on,file={tmp}/disk.img" ${xhci_stick}
    EXPECT "32768 blocks of 512 bytes, write-protected"
    "xhci: a write to the protected medium is refused" "blocks read, 0 written" "xhci demo ok")
  vtr_qemu_test(NAME kernel_xhci_storage_empty_virt_qemu IMAGE kernel_xhci_storage_demo TIMEOUT 120
    ARGS ${virt} ${xhci_bus} --blank-disk 64 ${stick_marked} --drive if=none,id=d0
    --device usb-storage,drive=d0,bus=xhci.0,port=1,removable=on --monitor
    --input "\\x01cchange d0 {tmp}/disk.img raw\\n\\x01c"
    --input-after "xhci: the stick has no medium" --disk-holds "67108352=vtr: the last block"
    EXPECT "unit 0 of 1, 131072 blocks of 512 bytes, writable" ${stick_checked} "xhci demo ok")
  vtr_qemu_test(NAME kernel_xhci_storage_units_virt_qemu IMAGE kernel_xhci_storage_demo TIMEOUT 120
    ARGS ${virt} ${xhci_bus} ${stick_file} 64 ${stick_marked}
    --blockdev driver=null-co,node-name=d1,size=1048576
    --device usb-bot,id=bot,bus=xhci.0,port=1 --device scsi-hd,bus=bot.0,scsi-id=0,lun=0,drive=d0
    --device scsi-hd,bus=bot.0,scsi-id=0,lun=1,drive=d1 --monitor
    --input "\\x01cqom-set bot attached true\\n\\x01c" --input-after "xhci: waiting for a stick"
    EXPECT "unit 0 of 2, 131072 blocks of 512 bytes, writable" ${stick_checked} "xhci demo ok")
  # Sticks that are only read, every byte of them as before: an empty one, one whose first block
  # is zeros with data after it (ext4 on a whole stick starts so), one with data 4 KiB after an
  # old mark (as mdadm leaves it), and a marked one whose first block cannot be read.
  set(stick_only_read "the stick does not carry the mark: it was only read"
    "printf 'vtr: overwrite this disk' . sudo dd of=/dev/sdX bs=64K conv=sync,fsync"
    "blocks read, 0 written, 0 recoveries" "xhci demo ok")
  vtr_qemu_test(NAME kernel_xhci_storage_unmarked_virt_qemu IMAGE kernel_xhci_storage_demo
    TIMEOUT 120 ARGS ${virt} ${xhci_bus} ${stick_file} 64 --disk-unchanged ${xhci_stick}
    EXPECT ${stick_only_read})
  vtr_qemu_test(NAME kernel_xhci_storage_ext4_virt_qemu IMAGE kernel_xhci_storage_demo
    TIMEOUT 120 ARGS ${virt} ${xhci_bus} ${stick_file} 64 --disk-text "1024=a superblock"
    --disk-unchanged ${xhci_stick} EXPECT ${stick_only_read})
  vtr_qemu_test(NAME kernel_xhci_storage_old_mark_virt_qemu IMAGE kernel_xhci_storage_demo
    TIMEOUT 120 ARGS ${virt} ${xhci_bus} ${stick_file} 64 ${stick_mark}
    --disk-text "4096=a superblock" --disk-unchanged ${xhci_stick} EXPECT ${stick_only_read})
  vtr_qemu_test(NAME kernel_xhci_storage_unreadable_virt_qemu IMAGE kernel_xhci_storage_demo
    TIMEOUT 120 ARGS ${virt} ${xhci_bus} --blank-disk 64 ${stick_mark} --disk-unchanged
    --drive "if=none,id=d0,driver=blkdebug,image.driver=raw,image.file.driver=file,image.file.filename={tmp}/disk.img,inject-error.0.event=none,inject-error.0.iotype=read,inject-error.0.sector=0"
    ${xhci_stick} --expect-status 35
    EXPECT "the stick failed: io_failure" "blocks read, 0 written")
  vtr_kernel_image(NAME kernel_xhci_storage_pull_demo SOURCES demo/xhci_demo.cpp
    DEPS aarch64-kernel xhci usb pools executor block fat exfat)
  target_compile_definitions(kernel_xhci_storage_pull_demo PRIVATE VTR_XHCI_STORAGE VTR_STORAGE_PULL)
  vtr_qemu_test(NAME kernel_xhci_storage_pull_virt_qemu IMAGE kernel_xhci_storage_pull_demo
    TIMEOUT 120
    ARGS ${virt} ${xhci_bus} ${stick_file} 64 ${xhci_stick} --monitor
    --input "\\x01cdevice_del stick\\n\\x01c" --input-after "xhci: reading the stick"
    EXPECT "the stick is gone during a read .io_failure, not_connected. after some reads"
    "xhci demo ok")
  # Pay for use: an image without xHCI links none of it, and the DWC2 image (the Pis'
  # USB) none either.
  if(VTR_BUILD_TESTS)
    add_test(NAME kernel_xhci_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:kernel_pci_demo>
      --forbid "vtr::xhci::")
    add_test(NAME kernel_xhci_dwc2_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:kernel_usb_demo>
      --forbid "vtr::xhci::" --require "vtr::dwc2::")
    add_test(NAME kernel_xhci_demo_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:kernel_xhci_demo>
      --require "vtr::xhci::host<" --forbid "vtr::dwc2::" --forbid "vtr::usb::hub_"
      --forbid "vtr::usb::msc::" --forbid "vtr::usb::root_watcher" --forbid "vtr::usb::shared_bus")
    add_test(NAME kernel_xhci_watch_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:kernel_xhci_watch_demo>
      --require "vtr::usb::root_watcher<" --forbid "vtr::usb::hub_")
    set_tests_properties(kernel_xhci_watch_footprint PROPERTIES
      LABELS "footprint;build-target:kernel_xhci_watch_demo")
    add_test(NAME kernel_usb_storage_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:kernel_usb_kbd_demo>
      --require "vtr::usb::hub_" --forbid "vtr::usb::msc::")
    add_test(NAME kernel_xhci_storage_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:kernel_xhci_storage_demo>
      --require "vtr::usb::msc::disk<")
    set_tests_properties(kernel_usb_storage_footprint PROPERTIES
      LABELS "footprint;build-target:kernel_usb_kbd_demo")
    set_tests_properties(kernel_xhci_storage_footprint PROPERTIES
      LABELS "footprint;build-target:kernel_xhci_storage_demo")
    set_tests_properties(kernel_xhci_footprint PROPERTIES
      LABELS "footprint;build-target:kernel_pci_demo")
    set_tests_properties(kernel_xhci_dwc2_footprint PROPERTIES
      LABELS "footprint;build-target:kernel_usb_demo")
    set_tests_properties(kernel_xhci_demo_footprint PROPERTIES
      LABELS "footprint;build-target:kernel_xhci_demo")
  endif()

  # The mini UART as the console, as on a Pi 3 whose PL011 serves Bluetooth: the tree's
  # stdout-path names serial1, QEMU's second serial port (--serial 1).
  vtr_dtb(NAME raspi3b_mini_uart SOURCE ${CMAKE_CURRENT_LIST_DIR}/dts/raspi3b.dts
    SET /chosen:stdout-path=serial1:115200n8)
  vtr_kernel_image(NAME kernel_mini_uart_demo SOURCES demo/bcm_demo.cpp DEPS aarch64-kernel)
  target_compile_definitions(kernel_mini_uart_demo PRIVATE VTR_DEMO_MINI_UART)
  vtr_qemu_test(NAME kernel_mini_uart_raspi3b_qemu IMAGE kernel_mini_uart_demo TIMEOUT 60
    ARGS --machine raspi3b --dtb ${VTR_DTB_raspi3b_mini_uart} --serial 1
    EXPECT "entered at EL2" "mini uart: hello from the AUX UART" "bcm demo ok")
  # Reset and power-off through the PM block: QEMU resets (and with -no-reboot exits 0)
  # or shuts down; no semihosting exit is reached.
  vtr_kernel_image(NAME kernel_reset_demo SOURCES demo/bcm_demo.cpp DEPS aarch64-kernel)
  target_compile_definitions(kernel_reset_demo PRIVATE VTR_DEMO_RESET)
  vtr_qemu_test(NAME kernel_reset_raspi3b_qemu IMAGE kernel_reset_demo TIMEOUT 60
    ARGS ${raspi3b} --expect-status 0 EXPECT "resetting through the PM watchdog")
  vtr_kernel_image(NAME kernel_poweroff_demo SOURCES demo/bcm_demo.cpp DEPS aarch64-kernel)
  target_compile_definitions(kernel_poweroff_demo PRIVATE VTR_DEMO_POWEROFF)
  vtr_qemu_test(NAME kernel_poweroff_raspi3b_qemu IMAGE kernel_poweroff_demo TIMEOUT 60
    ARGS ${raspi3b} --no-semihosting --expect-status 0 EXPECT "powering off through the PM block")
  # Costs timed in the guest (TCG: comparable between runs, not a real core's).
  vtr_kernel_image(NAME kernel_runtime_bench SOURCES benchmarks/runtime_bench.cpp
    DEPS aarch64-kernel)
  vtr_qemu_test(NAME kernel_runtime_bench_qemu IMAGE kernel_runtime_bench TIMEOUT 120
    EXPECT "mailbox round trip" "runtime bench ok")
  # Footprint gate: a kernel image carries the AArch64 backend and the board drivers, and
  # none of UEFI, x86 or ACPI.
  if(VTR_BUILD_TESTS)
    add_test(NAME kernel_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:kernel_validate>
      --forbid "vtr::x86_64::" --forbid "vtr::uefi::" --forbid "vtr::acpi::"
      --require "vtr::aarch64::" --require "vtr::devicetree::" --require "vtr::platform::"
      --require "vtr::bcm2835::")
    set_tests_properties(kernel_footprint PROPERTIES
      LABELS "footprint;build-target:kernel_validate")
  endif()
elseif(NOT VTR_FREESTANDING)
  # On any host: the board description read from the QEMU machines' trees. board.hpp
  # needs only devicetree; the platform itself is not a host component.
  vtr_test(NAME aarch64_kernel_board_test SOURCES tests/board_test.cpp DEPS devicetree pci)
  if(VTR_BUILD_TESTS)
    target_include_directories(aarch64_kernel_board_test PRIVATE ${CMAKE_CURRENT_LIST_DIR}/include
      ${VTR_ROOT}/libraries/platform/devicetree/tests) # fdt_builder.hpp
    # The seed trees, by absolute path: __FILE__ is relative under ccache's base_dir.
    target_compile_definitions(aarch64_kernel_board_test PRIVATE
      VTR_DEVICETREE_CORPUS="${VTR_ROOT}/libraries/platform/devicetree/fuzz/corpus")
    # The tree compiler the boards' trees go through (tools/image-builder/dts2dtb.py).
    add_test(NAME dts2dtb_test COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/image-builder/dts2dtb_test.py)
    set_tests_properties(dts2dtb_test PROPERTIES LABELS build-nothing)
  endif()
endif()
