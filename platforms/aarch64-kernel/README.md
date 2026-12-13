# aarch64-kernel

Status: experimental (0.1.0). Decisions 0049, 0050.

The AArch64 composition root for boards without UEFI: an arm64 Image (`kernel8.img` on a
Raspberry Pi) that the firmware, or QEMU's `-kernel`, enters as it enters Linux, with the
device tree's address in x0. One image runs on QEMU `raspi3b`, `raspi4b`, `virt` and
`xlnx-zcu102`; everything about the machine comes from the tree.

- `src/entry.cpp`: the Image header; the entry drops from EL2 to EL1, parks a secondary
  or an EL3 entry, applies the image's own relocations, clears bss, then parses the tree,
  builds the memory provider from its memory less the image, the tree, its reservations
  (the header's `/memreserve/` entries and `/reserved-memory`'s placed regions) and the
  low 64 KiB (the spin tables), and hands the machine to `hal/aarch64` (which, entered
  with the caches off, invalidates the image's lines before turning them on).
- `include/vtr/platform/board.hpp`: `board::describe(tree)`, what the platform needs from
  the tree (memory, reservations, console, interrupt controller, PSCI, the BCM2835
  blocks, SD, USB, Ethernet), every address translated through the bus `ranges`;
  `each_free` (the memory the provider gets), `startable_cores` and `release_allowed`
  (a spin table's release address must lie outside the image, the tree and the memory
  handed out; a core listed twice is started once); `find_gem` (the first enabled
  Cadence GEM, the MDIO address its `phy-handle` names, its `pclk` rate); `rng_seed` and
  `wipe_seed` (the firmware's seed and its erasure).
- `src/board.cpp`: the console on the PL011, the mini UART or the Cadence UART; the
  interrupt dispatch: `bind_irq` takes the tree's specifier, a GIC SPI's three cells
  (raspi4b, virt, xlnx-zcu102) or a BCM2835 line's two (raspi3b); a level line is masked
  when it fires and `rearm_irq` unmasks it. The BCM2836 per-core controller (each
  core's timer and mailbox 0, the doorbell); the entropy source (FEAT_RNG, else the
  BCM2835 RNG, else the firmware's `/chosen/rng-seed`: at least 32 bytes, not one byte
  repeated, folded into a SipHash key, wiped from the tree, expanded in counter mode;
  decision 0066; our `zcu102.dts` carries a placeholder that QEMU overwrites with random
  bytes when it loads the tree, at every reset, and a board's bootloader must replace);
  power-off and reset.
- `src/smp.cpp`: `cores()` and `start_cores` from `/cpus` (decision 0059): each core's
  `enable-method`, `spin-table` with its `cpu-release-addr` (the Pis) or `psci` (virt by
  HVC, xlnx-zcu102 by SMC). A started core entered at EL2 (PSCI starts cores at the
  highest non-secure EL there is; a spin table where the firmware left them) drops to
  EL1 as the boot core does.
- `src/pci.cpp`: the PCIe host bridge from the tree (`pci-host-ecam-generic`; decision
  0090): `pci_host()`, `pci_config()` (the ECAM window mapped on first use, buses from
  `bus-range` clipped to the window), `pci_bridge()` and `pci_resources()` (the `ranges`
  windows by kind), `pci_bind_intx(route, line)` (a swizzled pin through
  `interrupt-map` to a wired line) and `pci_dma()` (the identity, coherent domain, only
  when the tree says `dma-coherent` with no `iommu-map` and no `dma-ranges`). Nothing
  enumerates on its own: an image calls `pci::assign` (`demo/pci_demo.cpp`).
- `dts/`: the trees for the QEMU machines that make none (decision 0049), compiled by
  `tools/image-builder/dts2dtb.py`.

The arch-neutral platform names are those of `aarch64-uefi` (`platform.hpp`).

Run: `tools/check.py test -p qemu-aarch64-kernel kernel_validate_raspi3b_qemu`, or
`tools/test-runner/qemu_run.py --arch aarch64-kernel --machine raspi4b --dtb
build/qemu-aarch64-kernel/vtr/aarch64-kernel/raspi4b.dtb --image
build/qemu-aarch64-kernel/vtr/aarch64-kernel/kernel_validate.img`. QEMU 11.1.4 from
`~/.local/opt/qemu-11.1.4` (decision 0049) for all four machines. The profile builds with `-mstrict-align`: the image runs with the
MMU off until `hal/aarch64` switches the tables, and an unaligned access to Device memory
faults. What each machine reports: `design/hardware/qemu-boards.md`.

Untrusted input: none (the firmware's tree is parsed by `devicetree`, which is fuzzed with these machines' trees as seeds; the firmware's property answers by `bcm2835`, fuzzed)
Footprint gate: `kernel_footprint`

## Files

- `include/vtr/platform/platform.hpp`: the platform an image is written against (decision
  0050): `app_main`, `start_cores` and decision 0036's arch-neutral names.
- `include/vtr/platform/board.hpp`: what the platform reads from a board's device tree,
  the same way on every machine (raspi3b, raspi4b, virt, xlnx-zcu102).
- `src/entry.cpp`: the arm64 Image header, the drop to EL1, relocation, the device tree,
  the machine and memory, then the call into the application.
- `src/board.cpp`: the board's devices as the tree names them: the console UART, the
  BCM2836 and BCM2835 interrupt controllers and their dispatch, entropy, power-off.
- `src/board_detail.hpp`: internal: what `entry.cpp` asks of `board.cpp`.
- `src/pci.cpp`: PCI Express from the tree's ECAM host bridge (decision 0090): the
  windows as resources for `pci::assign`, INTx routing.
- `src/smp.cpp`: core start from the tree's cpu nodes and enable-method (spin-table or
  PSCI; decision 0037), in its own file so an image that starts no core links none of it.

## Ownership, interrupts, allocation
The boot stack is 16 KiB in bss until `hal/aarch64` switches to the main stack. The
device drivers live in static storage, constructed in place when the tree names them;
nothing is allocated before the memory provider exists. On the BCM2836 path the IRQ
handler reads core 0's source register once per entry and handles at most 32 BCM2835
lines in one entry; an unbound line is masked and counted as foreign.

## Not supported
- A core stopping and starting again (no CPU_OFF; a spin-table core cannot be returned
  to the firmware's loop).
- More than 32 wired GIC lines bound at once (`aarch64::max_wired`); a BCM2835 line bound
  twice is refused.
- PCIe on the Pi boards (QEMU does not model it), ACPI, GICv3.
- A PCIe host whose `bus-range` does not start at 0 (`pci_host()` is empty), an IOMMU
  (`pci_dma()` is empty), more than one host bridge (the first is used).
- Boards entered at EL3 (they park): no TF-A-less boot.
- More than `board::max_reserved` (16) memory reservations: the boot stops with the
  problem rather than hand out one.

## Known hazards
Fixed per the Arm architecture and the manuals, but no QEMU or model test can fail
without them (TCG has no caches and runs cores in order); phase 15 verifies them:
- The BCM2836 doorbell (`bcm_irq`): the mailbox clear is a Device store that may
  complete late; a DSB orders it before the doorbell word is taken (P13B-5).
- Memory written with the MMU and caches off (relocations, bss, the page tables, the
  boot stack) is invalidated to the point of coherency, and the instruction cache too,
  before the caches go on (`hal/aarch64` `setup`, P13B-7).
- Reserved memory is kept out of the provider but stays in the identity map (normal,
  cacheable): a `no-map` region (a secure carve-out) can be fetched speculatively.
- The console and a `pl011::port` on the same PL011 write DR with no arbitration
  (`hal/arm` README); `demo/uart_demo.cpp` prints nothing while its stream runs.
- `bind_irq` marks a BCM2835 line bound only once the controller took it (P13B-13); a
  refused line left marked had no effect other than the mark, so no test shows it.
## Verification
On QEMU 11.1.4 (TCG): `kernel_validate_{raspi3b,raspi4b,virt,zcu102}_qemu` (the
validation image: CPU ID registers, the tree's description, PCI on virt enumerated with
each port's link, SD and USB
controller IDs, the firmware's answers on raspi3b, the entropy source), `kernel_bcm_raspi3b_qemu`,
`kernel_pci_virt_qemu` and `kernel_pci_aer_virt_qemu` (`demo/pci_demo.cpp`: assignment
over root ports, bridges and a switch checked against the registers, INTx, MSI and MSI-X
from an e1000e, a secondary bus reset and restore, an injected AER error),
`kernel_pci_footprint` (an image that does not use PCI links none of it),
`kernel_mini_uart_raspi3b_qemu`, `kernel_reset_raspi3b_qemu`,
`kernel_poweroff_raspi3b_qemu`, `kernel_runtime_bench_qemu`, `kernel_footprint` (no
UEFI, x86 or ACPI code in the image). Every core on all four machines:
`kernel_smp_*_qemu`, `kernel_doorbell_*_qemu`, `kernel_coherence_*_qemu`
(`demo/coherence_demo.cpp`: an atomic counter, a spinlock-protected counter and 300
barrier rounds over shared and per-core cache lines, no mismatch). Wired interrupts
through `bind_irq`: `kernel_uart_{raspi3b,raspi4b,virt}_qemu` (the console PL011 as an
interrupt-driven byte stream in loopback, `demo/uart_demo.cpp`) and
`kernel_uart_input_{raspi3b,raspi4b,virt,zcu102}_qemu` (a line typed on the host,
`qemu_run.py --input`, read through the receive interrupt),
`kernel_uart_bulk_{raspi3b,raspi4b,virt}_qemu` (a 600-byte burst from the host fills the
receive ring unread, then 2000 bytes go out by the transmit interrupt and the burst is
read: P13B-1). The Cadence GEM on xlnx-zcu102: `kernel_gem_zcu102_qemu`
(`demo/gem_demo.cpp`: the packet contract with the PHY in loopback, frames by interrupt
on GIC SPI 57, 67 frames around rings of 32), the PHY's ID and `entropy: rng-seed` in
`kernel_validate_zcu102_qemu`, and the M1 web app (`examples/web-app/kernel.cpp`,
`m1_kernel_zcu102`). With EL2 (`virtualization=on`): `kernel_smp_virt_el2_qemu` and
`kernel_smp_zcu102_el2_qemu` (PSCI starts the cores at EL2: P13B-2). QEMU's raspi4b
wires no BCM2835 GPU line (the system timer) to its GIC, so `kernel_bcm_*` runs on
raspi3b only. On the host: `aarch64_kernel_board_test` (`describe` on the four
machines' trees; reservations cut out of free memory; release addresses and duplicate
cpu nodes) and `dts2dtb_test` (the tree compiler's expressions and `/memreserve/`).

## Benchmarks
`benchmarks/runtime_bench.cpp` (`kernel_runtime_bench_qemu`): the clock reads, a
mailbox round trip and an RNG word, timed in the guest under TCG (they compare the
paths with each other, not with a Cortex-A53). Not yet recorded: the machine was shared
(load average 60 to 87) while this landed.
