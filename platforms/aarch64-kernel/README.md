# aarch64-kernel

Status: experimental (0.1.0). Decisions 0049, 0050.

The AArch64 composition root for boards without UEFI: an arm64 Image (`kernel8.img` on a
Raspberry Pi) that the firmware, or QEMU's `-kernel`, enters as it enters Linux, with the
device tree's address in x0. One image runs on QEMU `raspi3b`, `raspi4b`, `virt` and
`xlnx-zcu102`; everything about the machine comes from the tree.

- `src/entry.cpp`: the Image header; the entry drops from EL2 to EL1, parks a secondary
  or an EL3 entry, applies the image's own relocations, clears bss, then parses the tree,
  builds the memory provider from its memory less the image, the tree, its reservations
  and the low 64 KiB (the spin tables), and hands the machine to `hal/aarch64`.
- `include/vtr/platform/board.hpp`: `board::describe(tree)`, what the platform needs from
  the tree (memory, console, interrupt controller, PSCI, the BCM2835 blocks, SD, USB,
  Ethernet), every address translated through the bus `ranges`.
- `src/board.cpp`: the console on the PL011, the mini UART or the Cadence UART; the
  BCM2836 and BCM2835 interrupt controllers' dispatch (`bind_irq` takes the tree's
  two-cell specifiers; a line is masked when it fires and `rearm_irq` unmasks it);
  the entropy source (FEAT_RNG, else the BCM2835 RNG); power-off and reset.
- `dts/`: the trees for the QEMU machines that make none (decision 0049), compiled by
  `tools/image-builder/dts2dtb.py`.

The arch-neutral platform names are those of `aarch64-uefi` (`platform.hpp`).

Run: `tools/check.py test -p qemu-aarch64-kernel kernel_validate_raspi3b_qemu`, or
`tools/test-runner/qemu_run.py --arch aarch64-kernel --machine raspi4b --dtb
build/qemu-aarch64-kernel/vtr/aarch64-kernel/raspi4b.dtb --image
build/qemu-aarch64-kernel/vtr/aarch64-kernel/kernel_validate.img`. QEMU 11.1.4 from
`~/.local/opt/qemu-11.1.4` (decision 0049); xlnx-zcu102 on the system QEMU 8.2 until
that build has pixman. The profile builds with `-mstrict-align`: the image runs with the
MMU off until `hal/aarch64` switches the tables, and an unaligned access to Device memory
faults. What each machine reports: `design/hardware/qemu-boards.md`.

Untrusted input: none (the firmware's tree is parsed by `devicetree`, which is fuzzed with these machines' trees as seeds; the firmware's property answers by `bcm2835`, fuzzed)
Footprint gate: `kernel_footprint`

## Ownership, interrupts, allocation
The boot stack is 16 KiB in bss until `hal/aarch64` switches to the main stack. The
device drivers live in static storage, constructed in place when the tree names them;
nothing is allocated before the memory provider exists. On the BCM2836 path the IRQ
handler reads core 0's source register once per entry and handles at most 32 BCM2835
lines in one entry; an unbound line is masked and counted as foreign.

## Not supported
- More than one core: secondaries stay in the firmware's spin loop (raspi) or are never
  started (PSCI). Spin-table SMP is open (phase 13b).
- The GIC path's wired interrupts through `bind_irq` (virt, raspi4b, zcu102): it
  returns false there; MSI through v2m is `hal/aarch64`'s.
- PCIe on the Pi boards (QEMU does not model it), ACPI, GICv3.
- Boards entered at EL3 (they park): no TF-A-less boot.

## Verification
On QEMU 11.1.4 (TCG): `kernel_validate_{raspi3b,raspi4b,virt,zcu102}_qemu` (the
validation image: CPU ID registers, the tree's description, PCI on virt, SD and USB
controller IDs, the firmware's answers on raspi3b, the entropy source), `kernel_bcm_raspi3b_qemu`,
`kernel_mini_uart_raspi3b_qemu`, `kernel_reset_raspi3b_qemu`,
`kernel_poweroff_raspi3b_qemu`, `kernel_runtime_bench_qemu`, `kernel_footprint` (no
UEFI, x86 or ACPI code in the image). On the host: `aarch64_kernel_board_test`
(`describe` on the four machines' trees).

## Benchmarks
`benchmarks/runtime_bench.cpp` (`kernel_runtime_bench_qemu`): the clock reads, a
mailbox round trip and an RNG word, timed in the guest under TCG (they compare the
paths with each other, not with a Cortex-A53). Not yet recorded: the machine was shared
(load average 60 to 87) while this landed.
