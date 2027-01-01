# hal

The hardware abstraction layer ([decision 0025](../design/decisions/0025-compile-time-hal.md)):
every hardware-, hypervisor- or host-OS-specific implementation lives here, behind the
concepts the portable libraries define (streams, datagrams, packet devices, clocks,
entropy, memory providers, PCI configuration access, the virtio transport, the executor's
interrupt and idle sources, and the machine services in `libraries/platform/machine`).
Selection is static: a composition names the backend types it uses, so an unselected
backend adds nothing.

Outside `hal/`, `platforms/` and `tools/`, no non-test source of a component may include
an OS or hardware header or use inline assembly; `tools/check-deps` enforces it
([dependency rules](../design/dependency-rules.md)). `examples/` holds no components and
is not checked. Components here
have kind `hosted` (an operating system API), `driver` (a device, through explicit bus,
DMA and interrupt interfaces) or `machine` (CPU and firmware code), and those kinds live
only here.

| Backend | Components | Kind |
|---|---|---|
| `linux/` | `uring` (io_uring sockets, TAP), `audio-linux` (ALSA client playback; decision 0296), `desk-board` (the computer as the board of a device's program, with a TAP device as its network card; decision 0271), `random-linux` (getrandom), `secrets-linux` (a secret in a file of its user's, and a passphrase from the terminal; decision 0279), `allocators-hosted` (mmap), `topology-linux` (sysfs), `throw-trace-linux` (throw-trace's capture by interposition, dlsym; a program's appended name table, mmap), `log-linux` (the log console on stderr, isatty, NO_COLOR), `gheap-linux` (the general heap of a process), `malloc-shim` (the C allocation functions over it, a test vehicle), `x509-linux` (the authorities that the system trusts, from its PEM file; decision 0242), `dns-linux` (names as the system finds them, from its hosts file and name servers; decision 0248), `net-linux` (all of these for a program with sockets, as one object; decision 0261) | hosted |
| `windows/` | `allocators-windows` (VirtualAlloc2; decision 0210), `iocp` (sockets over a completion port; decision 0211; a doorbell for other threads, decision 0214), `ioring` (files on an I/O ring that the port serves; decision 0212), `rio` (TCP and UDP over Registered I/O, on the same port; decision 0213), `log-windows` (the log's console output, written by a thread; decision 0214), `random-windows` (BCryptGenRandom), `secrets-windows` (a secret in a file of its user's, and a passphrase from the console; decision 0279), `gheap-windows` (the general heap of a process; decision 0256), `throw-trace-windows` (throw-trace's capture, over the C++ runtime's functions; decision 0230), `iphelper` (name servers, interface addresses and their changes), `x509-windows` (the authorities that Windows trusts for servers, from its certificate stores; decision 0242), `dns-windows` (names by the servers and suffixes of its adapters and its hosts file; decision 0248), `net-windows` (the sockets and what a program needs with them, as one object; decision 0261), `audio-effect-windows` (a DLL of an effect for Windows' audio engine, and its installation on an output, tried in a virtual machine only; decision 0254), `audio-windows` (hosted client playback through the Windows audio engine; decision 0296) | hosted |
| `barrier/` | CPU-device ordering for DMA rings: `dma_wmb`, `dma_rmb`, `dma_mb` (outer-shareable DMBs on AArch64), the one idiom every ring driver uses (decision 0095) | driver |
| `virtio/` | the virtio driver: PCI transport, feature negotiation, net, blk | driver |
| `nvme/` | NVMe: one namespace over a polled I/O queue pair, the PCI register window | driver |
| `x86_64/` | CPU setup, paging, x2APIC and MSI, interrupt entry, TSC clock, RDSEED/RDRAND, COM1, MMIO, PCI port access | machine |
| `hyperv/` | the Hyper-V guest's side of the hypervisor's own interface: discovery, hypercalls, the reference time clock, SynIC messages and events, synthetic timers as the idle source (decision 0200); VMBus: offers, shared memory, channels and their rings (decision 0201); NetVSC, its network adapter, as an `io::packet_device` (decision 0202); StorVSC, its SCSI disks, as `io::block_device`s (decision 0203); all of it as one machine that runs a program, with a network card that outlives its adapters and the host's shutdown (decision 0265) | machine |
| `hyperv-board/` | such a machine as a board of `net::machine`, and the same on a simulated host in a simulated office (decision 0269) | machine |
| `aarch64/` | translation tables, vectors, the GIC's use (interrupt entry, wired lines, the inter-core doorbell), generic timer, FEAT_RNG, the PL011 console, PSCI and spin-table core start, semihosting | machine |
| `arm/` | Arm IP blocks shared by Arm boards (decision 0059): the GICv2 (GIC-400) with SGIs, wired SPIs and the v2m MSI frame; the PL011 UART, its interrupt-driven port and byte stream | driver |
| `cortex_m/` | NVIC, CMSDK timers (clock and idle deadline), MSPLIM stack limit, fault reports, CMSDK UART, semihosting | machine |
| `riscv/` | RV32 machine mode: trap vector on its own stack, `mtime` clock and `mtimecmp` deadline, software interrupt lines, PMP stack guard, exception reports, NS16550, semihosting | machine |
| `uefi/` | UEFI tables, ExitBootServices, the memory map, the RSDP and device tree, ConOut, the GOP framebuffer, reset | machine |
| `bcm2835/` | BCM2835-family blocks: the BCM2835 and BCM2836 interrupt controllers, system timer, mini UART, VideoCore mailbox and property channel, RNG, PM watchdog, reset and power-off; GPIO (the `gpio` concepts) and pads, CPRMAN, the thermal sensor, the board revision code, the framebuffer; SPI0, the AUX SPIs and the BSC I²C masters (the `spi` and `i2c` concepts), the legacy DMA engine and the PL011's bytes over it; clock outputs, PWM and PCM (the `pwm` and `i2s` concepts); the SDHOST SD controller (an `sd::host_controller`, decision 0080) | driver |
| `raspberry-pi/` | A Raspberry Pi 3's card slot and USB port as objects that start with one call, over `sdhci`, `dwc2` and `bcm2835`, and a simulated Pi (decision 0246) | driver |
| `cadence/` | Cadence IP blocks (Zynq UltraScale+, the Pi 5's RP1): the UART, the GEM Ethernet MAC and its MDIO port | driver |
| `designware/` | Synopsys DesignWare bus blocks over any `regs::bus`: DW_apb_i2c, DW_apb_ssi and DW_apb_i2s as the `i2c`, `spi` and `i2s` controllers (bounded in time, bus clear, native and GPIO chip selects, a stereo stream with its gaps reported), the DW_axi_dmac DMA controller (linked lists, handshakes, a lease queue, SPI over DMA), their register models; RP1's I²C, SPI, I²S and DMA and the RP2350's I2C build on it (decision 0098) | driver |
| `dwc2/` | Synopsys DesignWare USB 2.0 OTG core as a host (BCM283x; QEMU `raspi3b`), a `usb::host_controller` (decision 0070) | driver |
| `xhci/` | xHCI 1.2 USB host controller (QEMU `qemu-xhci`; the Pi 4's VL805 and the Pi 5's RP1 controllers), a `usb::host_controller` with a `usb::root_hub` per root port (decision 0091) | driver |
| `lan95xx/` | SMSC (Microchip) LAN95xx USB 2.0 Ethernet, the LAN9514 of the Pi 1 B+ to 3 B, as an `io::packet_device` over any `usb::host_controller` (decision 0081) | driver |
| `sdhci/` | SD Host Controller (the BCM283x Arasan "EMMC" block, QEMU `raspi3b` and `sdhci-pci`), an `sd::host_controller` by programmed I/O or ADMA2 (decision 0080) | driver |
| `e1000/` | Intel gigabit NICs: the 82574L (QEMU `e1000e`) and 82576 (QEMU `igb`), one driver with a chip each (decision 0060) | driver |
| `rp2350/` | Raspberry Pi RP2350 peripherals for the GPSDO HAT: clocks and PLLs with a glitch-free XIN switch, the 64-bit timer, also as a clock, GPIO and pads, pins that a task waits for, PIO (encoder, block driver, edge capture and PPS programs), the SPI master and slave, the I2C master with bus recovery, the UARTs (on `arm`'s PL011) and the receiver's UART switch, DMA (paced and chained channels, the capture ring, SPI by DMA), sound for an I2S amplifier by PIO and DMA (an `i2s::output`, decision 0278); tested against register models | driver |
| `pico2/` | A Raspberry Pi Pico 2 as one object that is given the list of what a program uses (pins, buttons, I2C, PWM, sound, text, the watchdog), over `rp2350`, and a simulated Pico 2 (decision 0276) | driver |
| `rp1/` | The Raspberry Pi RP1 (Pi 5) over PCIe: identification, BARs, blocks claimed once with their clocks and sources, MSI-X routing with IACK, reset recovery, PLLs and clock generators, GPIO bank 0 with its mux, pads and interrupts, the I²C, SPI, I²S and DMA blocks (on `designware`; DMA within RP1's SRAM), the PWM blocks, clock outputs and the ADC; the simulated RP1 the RP1 block drivers' tests use (decision 0097) | driver |
| `ti/` | Texas Instruments parts on SPI and I2C: the DAC8830 DAC and the TMP117 temperature sensor (GPSDO HAT) | driver |
| `sciosense/` | ScioSense parts on SPI: the AS6500 time-to-digital converter (GPSDO HAT) | driver |
| `skyworks/` | Skyworks timing parts on I2C: the Si534x clock generator and its DCO steps (GPSDO HAT) | driver |
| `sifive/` | SiFive blocks: the SPI controller of the FU540-C000 (QEMU `sifive_u`), as the `spi` controller, and its register model | driver |
| `wasm/` | A WebAssembly module in a browser: exports, text through one buffer, the runtime that the compiler calls, a panic as an error of the page; the page's side in JavaScript (decision 0238) | machine |

## Which component drives a device

A device's registers are in the `hal/` component that names it; the portable protocol
above a bus or a card is a library. "Model" means the QEMU device the tests use.

| Device | Component | Where |
|---|---|---|
| virtio-net, virtio-blk (PCI transport) | `hal/virtio` | `net.hpp`, `blk.hpp`, `pci_transport.hpp` |
| Intel 82574L (`e1000e`), 82576 (`igb`) | `hal/e1000` | `e1000e.hpp`, `igb.hpp` |
| NVMe controller | `hal/nvme` | `nvme.hpp` |
| PCI and PCIe configuration, enumeration | `libraries/platform/pci` (port access: `hal/x86_64`) | `pci.hpp`, `pcie.hpp` |
| ACPI tables; device trees | `libraries/platform/acpi`; `libraries/platform/devicetree` | |
| x2APIC, MSI, TSC, RDSEED/RDRAND, COM1 | `hal/x86_64` | `x86_64.hpp` |
| Hyper-V's SynIC, synthetic timers, reference time (QEMU's `hv-*` properties) | `hal/hyperv` | `synic.hpp`, `timer.hpp`, `reference_time.hpp` |
| Hyper-V's VMBus (QEMU's `vmbus-bridge`) | `hal/hyperv` | `vmbus.hpp`, `vmbus_channel.hpp` |
| Hyper-V's synthetic network adapter (NetVSC) | `hal/hyperv` | `netvsc.hpp` |
| Hyper-V's synthetic SCSI controller and its disks (StorVSC) | `hal/hyperv` | `storvsc.hpp` |
| Hyper-V's time synchronization service | `hal/hyperv` | `time_sync.hpp` |
| UEFI boot services, memory map, ConOut | `hal/uefi` | |
| GICv2 (GIC-400) and v2m MSI frame | `hal/arm` (its use on a core: `hal/aarch64`) | `gicv2.hpp` |
| PL011 UART, including the RP2350's | `hal/arm` (the boot console over it: `hal/aarch64`; its DMA on the BCM283x: `hal/bcm2835`) | `pl011.hpp`, `pl011_stream.hpp`; `pl011_dma.hpp` |
| Arm generic timer, FEAT_RNG, PSCI, spin-table start | `hal/aarch64` | |
| BCM2835 and BCM2836 interrupt controllers, system timer | `hal/bcm2835` | `intc.hpp`, `system_timer.hpp` |
| BCM283x mini UART, mailbox, RNG, PM watchdog, CPRMAN, thermal sensor, framebuffer | `hal/bcm2835` | `aux_uart.hpp`, `mailbox.hpp`, `rng.hpp`, `pm.hpp`, `cprman.hpp`, `thermal.hpp`, `framebuffer.hpp` |
| BCM283x GPIO and pads; SPI0, AUX SPI, BSC I²C; legacy DMA | `hal/bcm2835` (decision 0094) | `gpio.hpp`, `spi0.hpp`, `aux_spi.hpp`, `bsc.hpp`, `dma.hpp` |
| BCM283x clock outputs, PWM, PCM/I²S | `hal/bcm2835` (decision 0216) | `gpclk.hpp`, `pwm.hpp`, `pcm.hpp` |
| Cadence GEM Ethernet and its MDIO; Cadence UART | `hal/cadence` | `gem.hpp`, `uart.hpp` |
| Ethernet PHYs (clause 22, over MDIO) | `libraries/net/phy` | |
| DWC2 USB 2.0 OTG (host) | `hal/dwc2` | |
| xHCI USB host controller | `hal/xhci` | |
| USB hubs, CDC-ECM functions, HID keyboards (class drivers) | `libraries/platform/usb` | `hub.hpp`, `cdc_ecm.hpp`, `hid_keyboard.hpp` |
| SMSC LAN9514 and other LAN95xx (USB Ethernet) | `hal/lan95xx` | |
| SDHCI (the BCM283x Arasan "EMMC", `sdhci-pci`) | `hal/sdhci` | |
| A Raspberry Pi 3's card slot and USB port, each started by one call | `hal/raspberry-pi` | `card_slot.hpp`, `usb_port.hpp` |
| A Raspberry Pi Pico 2, started by one call | `hal/pico2` | `computer.hpp` |
| SDHOST (the BCM283x's own SD controller) | `hal/bcm2835` (decision 0080) | `sdhost.hpp` |
| SD memory cards (the card protocol) | `libraries/storage/sd` | |
| NVIC, CMSDK timers and UART (Cortex-M) | `hal/cortex_m` | `cmsdk_timer.hpp`, `cmsdk_uart.hpp` |
| RISC-V `mtime`/`mtimecmp`, PLIC, NS16550 | `hal/riscv` | `mtimer.hpp`, `plic.hpp`, `ns16550.hpp` |
| RP2350 clocks, timer, GPIO and pads, PIO, SPI, I2C, I2S, UARTs, DMA | `hal/rp2350` | one header each |
| RP1's PCIe endpoint (BARs, block claims, MSI-X), PLLs and clock generators, GPIO, I²C, SPI, I²S, PWM, clock outputs, ADC, DMA | `hal/rp1` | `rp1.hpp`, `clocks.hpp`, `gpio.hpp`, `i2c.hpp`, `spi.hpp`, `i2s.hpp`, `pwm.hpp`, `gpclk.hpp`, `adc.hpp`, `dma.hpp` |
| Synopsys DW_apb_i2c, DW_apb_ssi, DW_apb_i2s and DW_axi_dmac (RP1, RP2350) | `hal/designware` (decision 0098) | `i2c.hpp`, `i2c_bus.hpp`, `ssi.hpp`, `ssi_dma.hpp`, `i2s.hpp`, `axi_dmac.hpp`, `axi_dma_queue.hpp` |
| SiFive SPI (FU540-C000's QSPI controllers) | `hal/sifive` | `spi.hpp` |
| Serial NOR flash parts (over any SPI controller) | `libraries/storage/spi-nor` | `device.hpp` |
| TI DAC8830 DAC, TMP117 temperature sensor | `hal/ti` | `dac8830.hpp`, `tmp117.hpp` |
| ScioSense AS6500 time-to-digital converter | `hal/sciosense` | `as6500.hpp` |
| Skyworks Si534x clock generator | `hal/skyworks` | `si534x.hpp` |
| A computer with Linux as the board of a device, with a TAP device as its network card | `hal/linux/desk-board` | `board.hpp`, `network_card.hpp` |
| Linux io_uring sockets and TAP; `getrandom`; a secret's file and a passphrase (`secrets-linux`); `mmap`; sysfs topology; the C++ runtime's throw by `dlsym`; the log console on stderr; the general heap over `mmap`; `malloc` over that heap; the system's trusted authorities; names by its hosts file and name servers; its network as one object (`net-linux`) | `hal/linux/uring`; `random-linux`; `allocators-hosted`; `topology-linux`; `throw-trace-linux`; `log-linux`; `gheap-linux`; `malloc-shim`; `x509-linux`; `dns-linux` | |

### Which SPI and I2C abstraction a driver uses

Two families exist, and a driver takes the one that matches how it waits:

- **`serial-bus`** (`libraries/platform/serial-bus`, decision 0036): synchronous. A
  transfer completes before it returns. For drivers that run to completion on short
  register exchanges: the GPSDO HAT's parts (`hal/ti`, `hal/sciosense`, `hal/skyworks`)
  and the RP2350's controllers (`hal/rp2350`) use it.
- **`spi` and `i2c`** (with `gpio`, `i2s` and `pwm`; decision 0088): asynchronous. A
  transaction is an operation that owns its lease and completes by interrupt or DMA. A
  new device or controller driver is written against these, with their contract suites.
  The BCM283x controllers (`hal/bcm2835`), the DesignWare ones (`hal/designware`, RP1's
  through `hal/rp1`) and SiFive's (`hal/sifive`) implement them; `spi-nor`
  (`libraries/storage`) is the device driver over `spi`.

The two coexist; the HAT's drivers are not being ported (decision 0088, consequences).
`i2c::immediate` and `spi::immediate` make a controller of the second family out of one of
the first (decision 0243), so a program's own tasks run on the RP2350's buses too.
`hal/rp2350` has its own `gpio` type, which is not the `gpio` library's; its `gpio_bank`
has the pins that implement that library's concepts.

## Compositions

`platforms/x86_64-uefi` composes `x86_64` and `uefi` into a bootable image, and
`platforms/aarch64-uefi` composes `aarch64`, `arm` and `uefi` (decision 0036), and
`platforms/aarch64-kernel` composes `aarch64`, `arm`, `bcm2835` and `cadence` (decision 0050),
and `platforms/mps2-an505` composes `cortex_m` alone (decision 0038), and
`platforms/riscv32-virt` composes `riscv` alone (decision 0041).

Backends still to come (GICv3, VMBus's disks, the cloud NICs, GENET, DWC3, raw flash and others)
are planned in [PLAN.md](../PLAN.md) and its phase files, not here.

A component is `hal/<backend>/<name>/` when a backend has several (`hal/linux/uring/`), or
`hal/<name>/` when the backend is one component (`hal/virtio/`); either way it follows the
per-library layout of `libraries/`.
