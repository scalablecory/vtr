# bcm2835

Status: experimental (0.1.0). Decisions 0025, 0050.

Drivers for the BCM2835-family peripherals the Raspberry Pi 3 (BCM2837) and, where the
block is unchanged, the Pi 4 (BCM2711) share. Header-only templates over a
`regs::block` bus: `regs::mmio_bus` on a board, `regs::sim_space` in the tests. Every
address, interrupt and clock comes from the device tree (the platform translates the
nodes' `reg` through the bus ranges); nothing here knows a board.

- `vtr/bcm2835/intc.hpp`: `armctrl<B>`, the BCM2835 interrupt controller (two GPU banks
  and the basic bank, 72 lines named by the binding's `<bank irq>` cells), and
  `local_intc<B>`, the BCM2836 per-core controller (the generic-timer, mailbox and GPU
  routing). `armctrl::next_pending()` walks the basic bank, then the GPU interrupts
  basic_pending shows as shortcuts (bits 10 to 20: GPU 7, 9, 10, 18, 19, 53 to 57, 62),
  then the GPU banks through bits 8 and 9, as Linux's irq-bcm2835 does, so a shortcut
  interrupt is found whether or not the silicon also sets bit 8 or 9; a line is enabled
  and disabled one bit at a time (the registers are write-1-to-set and write-1-to-clear).
- `vtr/bcm2835/system_timer.hpp`: the 1 MHz free-running counter (`count()` reads the
  high word twice so a carry between the halves is never torn) and its four compare
  channels; channels 0 and 2 belong to the VideoCore and are refused. A channel matches
  on equality only, so `arm` reads the counter back after writing the compare and
  answers `compare::passed` when the time had already come (the caller fires by hand)
  instead of a match 71.6 minutes later. `system_clock<B>` is a `time::clock`.
- `vtr/bcm2835/aux_uart.hpp`: the mini UART (`aux_uart<Aux, Uart>`), 8N1 with the
  divisor computed from the core clock (`mini_uart_divisor`, refused when out of range),
  both FIFOs cleared at `init`.
- `vtr/bcm2835/mailbox.hpp`, `firmware.hpp`: the VideoCore mailbox (`mailbox<B>::call`;
  a call that ended without its answer leaves the buffer the VideoCore's, so the next
  call first waits for that answer, `reclaim`, and is refused with `abandoned` without
  touching the buffer until it comes),
  the property-channel buffer (`property_buffer`, bounds-checked tag parser) and
  `firmware<B, Memory>`, the property calls the platform makes (board and firmware
  revisions, ARM and VideoCore memory, MAC address, clock rates, power, temperature).
- `vtr/bcm2835/rng.hpp`: the hardware RNG (`rng<B>`) and `rng_hw<B>`, its adapter to
  `random::hardware_source` (the platform entropy source on the Pi 3, whose A53 has no
  FEAT_RNG).
- `vtr/bcm2835/pm.hpp`: the power-management block's watchdog, reset and power-off
  (`pm<B>`), every write carrying the PM password.

Phase 13f (decision 0092, proposed):

- `vtr/bcm2835/gpio.hpp`: `gpio_bank<B, Edges = false>`, the no-OS implementation of
  the portable GPIO concepts (`vtr::gpio`, decision 0088) over GPFSEL, GPSET, GPCLR,
  GPLEV, the event registers and GPPUD. `take_gpio<N>()` (claimed at compile time; a
  write is one store of a constant mask at a constant offset, `bcm2835_gpio_asm_check`)
  and `take_gpio(n)`; `take_output` writes the level before the function, so the line
  moves once; a pin given back is disarmed and an output becomes an input. Pin mux
  (`select`, `function`: GPFSEL read-modify-write) and the pull (`configure_pad`: GPPUD's
  set-up and hold of 150 cycles, timed by GPLEV reads). A pin is not a `toggle_output`
  (the block has no toggle register). With `Edges`, edge interrupts: `arm`,
  `wait_edge`, and `poll()` (the event source), which clears the status it reads,
  reports a pin armed for both edges as the edge its level shows, and counts status on
  pins nobody armed (`stray()`). `pads<B>`: drive strength, slew and hysteresis per
  group of pins (0 to 27, 28 to 45, 46 to 53), in the PM block with its password.
- `vtr/bcm2835/cprman.hpp`: `cprman<B>`, the clock manager. The PLLs (A, B, C, D, H) and
  their channels are read (rates from NDIV, FRAC, PDIV and the prescaler bit; a powered
  down or reset PLL is 0), never written. The ARM's generators (GP0 to GP2, PCM, PWM,
  UART, EMMC, TSENS, TIMER) are programmed by `set_rate`: stop, wait for BUSY to clear
  (bounded), DIV, then SRC and MASH, then ENAB in a write of its own, every write with
  the password; `divisor_for` rounds to the generator's fraction width and refuses
  divisors past DIVI or under MASH's minimum. The VPU's clock is the firmware's.
- `vtr/bcm2835/thermal.hpp`: `thermal<B>`, the temperature sensor (started from reset
  unless the firmware started it; a bounded wait for a valid conversion; the
  coefficients the tree's thermal zone gives, Linux's -538 and 407000 by default).
- `vtr/bcm2835/revision.hpp`: the board revision code decoded (`decode_revision`: new
  and old style; board type, SoC, memory, manufacturer, revision), the names and
  compatibles of each board and SoC, the SoC's core (MIDR part), and `check_board`, the
  running board against the one a composition was built for.
- `vtr/bcm2835/framebuffer.hpp`: the framebuffer through the property channel, allocated
  in one message (sizes, depth, pixel order, offset, allocate, pitch) and accepted only
  as asked: every tag answered, the sizes, depth and order as requested, the pitch and
  size holding the screen, the buffer inside the VideoCore's 1 GiB and outside the
  ARM's memory; otherwise it is given back. Blank, pan and palette; `fb_info::pixel`
  packs a colour for the depth and order.
- `firmware.hpp` gained the calls the phase needs: the board's serial and model, the
  customer OTP rows, the clocks the firmware owns (rate, range, measured rate, state,
  setting both), power domains (state, timing, `set_power_domain`), the temperature
  limit and the throttling state, each refused (`firmware_refusal`) when the answer
  names another id, the device does not exist or did not reach the state asked for.

Example: `examples/firmware_example.cpp` (the property calls over the mailbox model).

Untrusted input: the firmware's property-channel answers (`property_buffer::find_in`), fuzzed by `bcm2835_property_fuzz`; the board revision code, the throttling word and the framebuffer's answer (`decode_revision`, `throttle_state`, `parse_framebuffer`), fuzzed by `bcm2835_firmware_fuzz`
Footprint gate: `bcm2835_footprint`, `kernel_footprint`

## Ownership and lifetime
The drivers own no memory. `firmware` borrows the caller's 16-byte-aligned word buffer
for the property message and owns it for the duration of one call: it cleans the buffer
to memory before the doorbell and invalidates it after the answer, through the
`Memory` policy (`phys_of`, `clean`, `invalidate`), so a non-coherent board sees what the
VideoCore wrote. The bus address it hands the VideoCore is the physical address plus the
offset from the tree's `dma-ranges` (`0xc0000000` on the Pi 3, uncached alias).

## Bounded waits
Every wait on a register has a bound and a counter: CPRMAN's BUSY
(`cprman_max_polls`, `clock_error::busy`, `timeouts()`), the thermal sensor's VALID
(`thermal_max_polls`), GPPUD's set-up and hold (150 reads each), the mailbox's full and empty flags
(`mailbox_max_polls`, `mailbox_error::busy` or `no_answer`), the mini UART's transmit
FIFO (`aux_uart_max_polls`, a dropped byte is counted), the RNG's FIFO
(`rng_max_polls`, `timeouts()`). An answer on another channel is counted (`foreign()`)
and skipped, at most `mailbox_max_polls` times; `reclaim`'s wait for a late answer is
bounded the same way.

## Known hazards
- QEMU's GPIO has no pulls, pads, edge detection or GPIO interrupts (GPLEV mirrors
  GPSET and GPCLR), and moving pins 48 to 53 reparents its SD card: edges, pulls and
  pads are checked against the register model only (`gpio_model.hpp`), the silicon in
  phase 15.
- The OTP block's registers have no public description (QEMU stubs them): the customer
  rows are read through the firmware's tag, the raw registers not at all.
- The ARM clock and power state on QEMU: SET_CLOCK_RATE echoes the request without
  changing anything, and GET_POWER_STATE and the power timing are not answered.
- Whether the shortcut interrupts also set basic_pending bits 8 and 9 on the silicon is
  not settled by the manual; `next_pending` finds them either way (the model's
  `shortcuts` mode is the reading Linux's driver implies), and phase 15 checks it.

## Allocation
None. Each driver is the size of its bus (one pointer) plus its counters. A `gpio_bank`
without edges is its bus and 8 bytes of claims; with them it adds 54 latches and the
enable copies. A static pin is two pointers, a run-time pin three.

## Not supported
- GPIO: a toggle (no register for it), per-pin drive, slew or hysteresis (per group:
  `pads<B>`), level-triggered and asynchronous edge detection (GPHEN, GPLEN, GPAREN,
  GPAFEN), the BCM2711's pull registers (GPIO_PUP_PDN_CNTRL).
- CPRMAN: programming the PLLs and their channels (the firmware owns them), the VPU,
  H264, ISP, V3D, DSI and HDMI generators.
- The raw OTP registers; the private-key rows.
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
with the model's `faults()` at zero; a shortcut-only GPU interrupt found; a compare the
counter already passed reported; the buffer of a call that timed out left untouched
until its late answer is taken; the mini UART's FIFOs cleared by `init`. The models check the device's rules (the PM
password, write-1-to-clear, the mailbox's FIFO flags). On QEMU raspi3b
(`platforms/aarch64-kernel`): `kernel_bcm_raspi3b_qemu` (the system timer's match by
interrupt through both controllers, the generic timer through the local controller, the
RNG as the entropy source), `kernel_mini_uart_raspi3b_qemu`, `kernel_reset_raspi3b_qemu`,
`kernel_poweroff_raspi3b_qemu`, and `kernel_validate_raspi3b_qemu` (the firmware calls).

Phase 13f:
- `bcm2835_gpio_test` against `tests/gpio_model.hpp` (a GPIO block with per-pin wire,
  driver and pull state, write-1-to-clear event status, GPPUD's timing checked; the pads
  with their password): the GPIO contract suite with static and run-time pins, the level
  before the function, claims and give-back, the GPFSEL field, the pull's sequence and
  the refused pad options, the pad groups, edge kinds, stray status, give-back disarms.
  `bcm2835_gpio_asm_check`: AArch64 code (clang-20, -O2) for `take_gpio<17>()`'s write
  over the run-time base (`ldr` of the base, `mov #0x20000`, `str [x, #28]`), with a
  fixed base, a read, and a run-time pin.
- `bcm2835_soc_test` against `tests/clock_models.hpp` (CPRMAN at QEMU raspi3b's reset
  values, BUSY, the password and the reshaping rules checked; the thermal sensor): PLL,
  channel and generator rates, MASH and fractions, set_rate's sequence, a generator that
  never stops, every refusal, divisor rounding; the sensor's start, a firmware-started
  sensor, no valid conversion, the conversion; the revision codes and board checks.
- `bcm2835_firmware_test` against `tests/firmware_model.hpp` (written from the
  firmware's property interface: every tag the drivers send, with faults for unknown
  tags, wrong ids, a stuck power domain, short answers and each framebuffer refusal):
  serial, model, OTP, clocks, power domains, temperature, throttling and its sticky bits,
  the framebuffer (allocated, each fault refused and given back, requests refused before
  sending, blank, pan, palette, the answer's checks on words written by hand).
- On QEMU raspi3b, `kernel_soc_raspi3b_qemu` (`platforms/aarch64-kernel/demo/soc_demo.cpp`):
  the board and SoC from the revision code against the tree and MIDR, the OTP rows,
  `take_gpio<17>()` and `take_gpio(27)` driven and read back, ALT0, a pull; CPRMAN's
  PLLD and UART rates against the tree's UART clock, GP0 programmed, reprogrammed and
  stopped; the sensor (20.178 °C: QEMU's 25 °C through its offset, under Linux's
  coefficients) beside the firmware's 25 °C, limit and throttling; the firmware's
  clocks and the USB domain; a 640x480 framebuffer drawn in four colours, which the
  harness checks in a screendump (`qemu_run.py --screendump-after`, `--pixel`).
  `rpi_3b_no_function_qemu` and `rpi_zero_2w_no_function_qemu` check the board against
  the composition (the Zero 2 W image on raspi3b: another board with its SoC).
- Mutations (`tools/mutate.py`, 2026-12-13): 30 of 30 killed. Each removes a behaviour:
  GPPUD's wait, level before function, stray counting, the event clear, the
  both-edge kind, give-back disarm and output-to-input, the per-pin pad refusal, the
  GPFSEL field, the pads and CPRMAN passwords, the BUSY wait, ENAB alone, the PLL
  prescaler, MASH minimums and integer rounding, thermal VALID and the firmware-started
  sensor, the bus alias, ARM overlap, offset and pitch checks, id echoes, not_changed,
  no_device, a rate of 0, the OTP range and echo, the board check, old-style codes.
  The three tests build with `_GLIBCXX_ASSERTIONS`, so an `error()` read on a value
  aborts. Without it, one mutant survived by reading the value's bytes as an error.
- `bcm2835_firmware_fuzz`: 14.3 million runs in 60 s from the seed corpus, no finding.

## Benchmarks
`benchmarks/bcm2835_bench.cpp` times the property parser and the drivers' register
sequences over the models. Not yet measured: the machine was shared (load average 60 to
87) while this landed; numbers go here at the first quiet run
(`tools/bench/collect.py bcm2835_bench`). The guest-timed costs are in
`platforms/aarch64-kernel` (`kernel_runtime_bench_qemu`).
