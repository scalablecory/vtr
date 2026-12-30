# Phase 15: Hardware bring-up: the method, and an x86-64 machine

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

The owner's definition (2026-12-13): "the code is as done as it can possibly be. Now
we're turning subsystems on one by one on real hardware until they're all tested." Each
hardware target has a phase of its own: this one, x86-64 bare metal; 15b the RP2350; 15c the
ESP32; 15d to 15g the Raspberry Pi 3B, Zero 2 W, 4B and 5; 15h a ZynqMP board; and
[27](phase-27-gpsdo-hat-bench.md) the GPSDO HAT's bench. "Phase 15" elsewhere in the tree
means these phases together. No milestone before theirs waits for a board.

**Reached when** the bring-up image runs to its last step on an x86-64 machine and every
item below is done.

## The method, for every target

These phases write no new drivers or features. Everything that can be written without
hardware was written and tested in earlier phases (13b, 13f and 13g on QEMU and register
models; 13k for the parts with no emulation). Here each board's bring-up image (13k
item 2) turns its subsystems on in order. Each step does three things:
- runs the contract suites as the third backend, after the model and QEMU;
- walks the "To verify on hardware" list in each component's README;
- fixes what the hardware shows: the model first, then the driver, with a test that
  fails without the fix.

Each target's results go in `design/hardware/`, with each difference from the emulated
machine explained. Each run on a board is recorded from its log with
`tools/boards.py record`, which moves the board's support page (`platforms/support/`) to
"tested"; the test and the lines its log must have go in the board's manifest there first
(`hardware_tests`; phase 12n). Each target's cycle and latency costs are taken with 13k
item 4's harness, where the target has the part:
- interrupt entry and exit cycles;
- GPIO write latency, and UART, SPI and I²C transaction latency;
- the DMA setup crossover;
- Ethernet packets per second and cycles per packet;
- cache-maintenance cost and PCIe MMIO latency.

Measured with the PMU and, where needed, a logic analyzer.

Each phase starts when its target's code is done and the owner's hardware is at hand;
the order of the targets is the owner's to change. Items are independent and are done as
hardware becomes available.

## Items

### x86-64 bare metal

- [ ] The bring-up image on an x86-64 machine, to its last step. The results go in
      `design/hardware/`, with each difference from the emulated machine explained. Each
      run is recorded with `tools/boards.py record`.
- [ ] The compositions and contract suites on the machine, and the DMA, cache-coherency,
      interrupt and reset tests (13k item 3) run on it.
- [ ] Cycle and latency costs on the machine, with 13k item 4's harness (the list
      above).
- [ ] x86-64 bare metal on a real Intel NIC (13b's `e1000e` or `igb` driver, or a close
      relative).
- [ ] Verify what emulation could not show (moved from 13b on 2026-12-13), on x86-64:
      - Intel `e1000e`/`igb`: the reset settle delays and the 82576's EEPROM auto-read.
- [ ] The phase 6c platform checks on a real machine: own stack and guard page, IST
      stacks and page permissions, and every memory region of a real firmware map.
- [ ] NUMA tuning on a large server (13k item 7's code).
- [ ] HTTP/3 on every core of Windows behind a real network card: does a client's flow
      stay at one processor for as long as its connection lives (receive scaling, power
      profiles), and does the card count the ports of UDP in its hash? Decision 0289 item
      35 assumes both; only the loopback interface has been tried.
- From phase 21, A wait that goes to sleep opens its line, on cortex_m, riscv's PLIC, aarch64's level SPIs and the Pi's controller, where the program had to call enable_line, rearm_spi or rearm_irq after each interrupt, and a forgotten call left the line silent:
  - [ ] On a real PLIC, a completion for a source that nobody claimed (the first wait on
        a line) is shown harmless, or to bring one empty interrupt at most. The
        specification (1.0.0, "Interrupt Completion") does not say what a gateway does
        with it. QEMU's model accepts it; phase 15 has the board.

## Notes

### The rules of a bring-up, as the owner gave them on 2026-12-13

- **M5, M6 and M7 as defined on 2026-12-13** (replaced, kept for their bring-up rules):
  - M6 is hardware bring-up: phase 15, Hyper-V included.
  - M7 is the clouds that need the owner's accounts: phase 14.
  - Every other phase belongs to M5 (the owner folded M5b into M5).
  - Phases 14 and 15 start only after M5, independently of each other.
  - Bring-up only. M6 is "the code is as done as it can possibly be; now turn subsystems
    on one by one on real hardware until they're all tested". Phases 14 and 15 write no
    new drivers or features.
  - Any code they need is written before the bring-up (13f, 13k, 13g's Hyper-V and
    phase 14's "On QEMU" part) against QEMU or a model built from
    the best references, with the model's unconfirmed points in the README under "To
    verify on hardware".
  - Only the part of an item that needs a board moves to that board's bring-up phase
    (15 to 15h), and only the part that needs a cloud instance moves to phase 14's "On
    instances".
  - The part of an item that needs the owner (an approval, the Windows VM, listening,
    root on the development machine) is split out into its own item, so the software
    around it is done without waiting; since 2026-12-17 it sits in the owner's section
    of its milestone's phase (above), no longer in phase 15. Anything Claude can do
    without root (a per-user build, unpacked -dev packages) is done, not moved.
  - The 13f, 13k and 15 boundary (the owner, 2026-12-14): a driver whose device QEMU
    models or whose registers are public is 13f's; a part known only from references
    (device trees, other systems' drivers), a board composition, a bring-up image, or a
    measurement that needs no board is 13k's; anything that needs a board or a unit is
    15's (the board's phase, 15 to 15h; what needs the owner, the owner's section
    above). A README's "To verify on hardware"
    list is walked by the board's bring-up phase, not filed as an item in 13f.
