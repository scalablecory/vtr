# bcm2835

Status: experimental (0.1.0). Decisions 0025, 0048.

Drivers for the BCM2835-family peripherals the Raspberry Pi 3 (BCM2837) and, where the
block is unchanged, the Pi 4 (BCM2711) share. Header-only templates over a
`regs::block` bus: `regs::mmio_bus` on a board, `regs::sim_space` in the tests. Every
address, interrupt and clock comes from the device tree (the platform translates the
nodes' `reg` through the bus ranges); nothing here knows a board.

- `vtr/bcm2835/intc.hpp`: `armctrl<B>`, the BCM2835 interrupt controller (two GPU banks
  and the basic bank, 72 lines named by the binding's `<bank irq>` cells), and
  `local_intc<B>`, the BCM2836 per-core controller (the generic-timer, mailbox and GPU
  routing). `armctrl::next_pending()` walks the pending banks the way the binding
  describes; a line is enabled and disabled one bit at a time (the registers are
  write-1-to-set and write-1-to-clear).
- `vtr/bcm2835/system_timer.hpp`: the 1 MHz free-running counter (`count()` reads the
  high word twice so a carry between the halves is never torn) and its four compare
  channels; channels 0 and 2 belong to the VideoCore and are refused. `system_clock<B>`
  is a `time::clock`.
- `vtr/bcm2835/aux_uart.hpp`: the mini UART (`aux_uart<Aux, Uart>`), 8N1 with the
  divisor computed from the core clock (`mini_uart_divisor`, refused when out of range).
- `vtr/bcm2835/mailbox.hpp`, `firmware.hpp`: the VideoCore mailbox (`mailbox<B>::call`),
  the property-channel buffer (`property_buffer`, bounds-checked tag parser) and
  `firmware<B, Memory>`, the property calls the platform makes (board and firmware
  revisions, ARM and VideoCore memory, MAC address, clock rates, power, temperature).
- `vtr/bcm2835/rng.hpp`: the hardware RNG (`rng<B>`) and `rng_hw<B>`, its adapter to
  `random::hardware_source` (the platform entropy source on the Pi 3, whose A53 has no
  FEAT_RNG).
- `vtr/bcm2835/pm.hpp`: the power-management block's watchdog, reset and power-off
  (`pm<B>`), every write carrying the PM password.

Example: `examples/firmware_example.cpp` (the property calls over the mailbox model).

Untrusted input: the firmware's property-channel answers (`property_buffer::find_in`), fuzzed by `bcm2835_property_fuzz`
Footprint gate: `bcm2835_footprint`, `kernel_footprint`

## Ownership and lifetime
The drivers own no memory. `firmware` borrows the caller's 16-byte-aligned word buffer
for the property message and owns it for the duration of one call: it cleans the buffer
to memory before the doorbell and invalidates it after the answer, through the
`Memory` policy (`phys_of`, `clean`, `invalidate`), so a non-coherent board sees what the
VideoCore wrote. The bus address it hands the VideoCore is the physical address plus the
offset from the tree's `dma-ranges` (`0xc0000000` on the Pi 3, uncached alias).

## Bounded waits
Every wait on a register has a bound and a counter: the mailbox's full and empty flags
(`mailbox_max_polls`, `mailbox_error::busy` or `no_answer`), the mini UART's transmit
FIFO (`aux_uart_max_polls`, a dropped byte is counted), the RNG's FIFO
(`rng_max_polls`, `timeouts()`). An answer on another channel is counted (`foreign()`)
and skipped, at most `mailbox_max_polls` times.

## Allocation
None. Each driver is the size of its bus (one pointer) plus its counters.

## Not supported
- Interrupt-driven mini UART and mailbox (both polled); the PL011 is in `hal/aarch64`.
- FIQ routing; the BCM2836 mailboxes as an inter-core doorbell (single core).
- The BCM2711's RNG200 (a different block; QEMU does not model it) and its GIC-400 path
  for these peripherals (the GIC is `hal/aarch64`'s).
- The watchdog's countdown on QEMU (QEMU resets at once); it is checked against the model.

## Verification
`tests/bcm2835_test.cpp` against register models (`tests/models.hpp`): every driver's
register sequence and its refusals (lines past the banks, channels 0 and 2, divisors out
of range, misaligned buffers, a firmware that never answers or answers on another
channel, tags past the buffer, an RNG that never fills, writes without the password),
with the model's `faults()` at zero. The models check the device's rules (the PM
password, write-1-to-clear, the mailbox's FIFO flags). On QEMU raspi3b
(`platforms/aarch64-kernel`): `kernel_bcm_raspi3b_qemu` (the system timer's match by
interrupt through both controllers, the generic timer through the local controller, the
RNG as the entropy source), `kernel_mini_uart_raspi3b_qemu`, `kernel_reset_raspi3b_qemu`,
`kernel_poweroff_raspi3b_qemu`, and `kernel_validate_raspi3b_qemu` (the firmware calls).

## Benchmarks
`benchmarks/bcm2835_bench.cpp` times the property parser and the drivers' register
sequences over the models. Not yet measured: the machine was shared (load average 60 to
87) while this landed; numbers go here at the first quiet run
(`tools/bench/collect.py bcm2835_bench`). The guest-timed costs are in
`platforms/aarch64-kernel` (`kernel_runtime_bench_qemu`).
