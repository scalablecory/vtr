# aarch64-kernel

Status: experimental (0.1.0). Decisions 0049, 0050. How far each function of a board has
come: the support pages of the [Pi 3B](../support/rpi-3b.md),
[Zero 2 W](../support/rpi-zero-2w.md), [Pi 4B](../support/rpi-4b.md),
[Pi 5](../support/rpi-5.md) and [ZCU102](../support/zcu102.md).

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
  when it fires, and the next wait on a `platform::interrupt_source` (or `rearm_irq`)
  unmasks it (decision 0237), as does a wait on a program's own source whose gate calls
  `rearm_irq`. The BCM2836 per-core controller (each core's timer and mailbox 0, the
  doorbell); the entropy source (FEAT_RNG, else the BCM2835 RNG, else the firmware's
  `/chosen/rng-seed`: at least 32 bytes, not one byte repeated, folded into a SipHash key,
  wiped from the tree, expanded in counter mode; decision 0066; our `zcu102.dts` carries a
  placeholder that QEMU overwrites with random bytes when it loads the tree, at every
  reset, and a board's bootloader must replace); power-off and reset.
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
- `include/vtr/platform/raspberry_pi.hpp`: `raspberry_pi_start_up`, what
  `raspberry_pi::computer` asks of a start-up (decision 0273). The platform does not
  include it: only an image that does pays for it.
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
- `include/vtr/platform/pci_devices.hpp`: `pci_devices()`, the machine's PCI as one object
  for the drivers that start in one call (decision 0246), after `pci::assign`.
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
- `../uefi-common/src/trace.cpp` (shared): `print_trace()` and the crash's trace through
  the exception entry, as on `x86_64-uefi`; `vtr_kernel_image` links it.
- `../uefi-common/src/frame_names.cpp` (shared): each frame's name from the image's table
  (decision 0107 item 10), as on `x86_64-uefi`, unless the image says `NO_TRACE_NAMES`.
  `vtr_kernel_image` appends the table to the `.img` after the bss
  (`tools/image-builder/kernel_names.py`) and counts it in the header's image size, which
  `entry.cpp` takes as the image's end, so no page of it goes to the memory provider
  (`kernel_validate_*_qemu` checks the table lies inside). The table's bytes:
  `kernel_validate` 5,285, `web_app_kernel` 20,988.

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
  complete late; a DSB orders it before the doorbell word is taken.
- Memory written with the MMU and caches off (relocations, bss, the page tables, the
  boot stack) is invalidated to the point of coherency, and the instruction cache too,
  before the caches go on (`hal/aarch64` `setup`).
- Reserved memory is kept out of the provider but stays in the identity map (normal,
  cacheable): a `no-map` region (a secure carve-out) can be fetched speculatively.
- The console and a `pl011::port` on the same PL011 write DR with no arbitration
  (`hal/arm` README); `demo/uart_demo.cpp` prints nothing while its stream runs.
- `bind_irq` marks a BCM2835 line bound only once the controller took it; a
  refused line left marked had no effect other than the mark, so no test shows it.

## Verification
On QEMU 11.1.4 (TCG), on raspi3b, raspi4b, virt and xlnx-zcu102: the validation image
(`kernel_validate_*_qemu`); every core (`kernel_smp_*`, `kernel_doorbell_*`,
`kernel_coherence_*`, and at EL2); the memory providers' contracts and the page sizes that
map the memory (`kernel_paging_*_qemu`); wired interrupts through `bind_irq`
(`kernel_uart_*`, `kernel_uart_input_*`, `kernel_uart_bulk_*`); PCI on virt
(`kernel_pci_virt_qemu`, `kernel_pci_aer_virt_qemu`); the BCM2835 peripherals, mini UART,
reset and power-off on raspi3b; two programs over `raspberry_pi.hpp`, their screens read
(`kernel_parcel_counter_qemu`, `kernel_scale_display_qemu`); the Cadence GEM and the M1
web app on zcu102 (`kernel_gem_zcu102_qemu`, `m1_kernel_zcu102`). Footprint gates
`kernel_footprint` and `kernel_pci_footprint`. On the host: `aarch64_kernel_board_test`
and `dts2dtb_test`. What each checks is in `tests/README.md`.

## Benchmarks
`benchmarks/runtime_bench.cpp` (`kernel_runtime_bench_qemu`): the clock reads, a
mailbox round trip and an RNG word, timed in the guest under TCG (they compare the
paths with each other, not with a Cortex-A53). Not yet recorded: the machine was shared
(load average 60 to 87) while this landed.
