# 0092: The BCM2837's GPIO, clocks, thermal sensor, board detection and framebuffer

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-13
- Phase: 13f
- Governs: `hal/bcm2835/`

May be renumbered at merge if another record takes 0092 first.

## Context
Phase 13f's BCM2837 items: GPIO with pin mux and pads as the no-OS implementation of the
portable GPIO concepts (decision 0088), the clocks (CPRMAN, or the firmware where it owns
a clock) and power domains, the thermal sensor and the firmware's throttling state, OTP
and the board revision code checked against the composition, and the framebuffer through
the property channel. Everything runs on QEMU raspi3b and against models first; QEMU
models some of it (GPIO levels without edges or pulls, CPRMAN, a fixed-temperature
sensor, most property tags) and not the rest. Three questions shape the drivers: who owns
each block (the ARM or the VideoCore firmware), what a pin type costs, and how much of an
answer from the firmware is trusted.

## Decision
1. **GPIO is one bank type with edges as a template flag.** `gpio_bank<B, Edges>` claims
   pins (`take_gpio<N>()` checked at compile time, `take_gpio(n)` at run time) and hands
   out `pin<I>` objects that are `gpio::mmio_pin`s over the set/clear/level layout, so a
   static pin's write is one store of a constant at a constant offset (checked in the
   AArch64 code). Without `Edges` the bank holds no latches or enable copies (pay for
   use). A pin is not a `toggle_output`: the block has no toggle register, and a
   read-modify-write of GPLEV is not atomic against another writer.
2. **The pull is per pin, the rest of the pad per group.** `configure_pad` runs GPPUD's
   sequence and refuses drive, slew and hysteresis as unsupported; `pads<B>` sets those for
   the three groups in the PM block. Pretending a per-pin call works would change 27 other
   pins.
3. **Edges are detected synchronously on rising and falling enables**, cleared when read,
   and a pin armed for both reports the edge its level shows (equal to the last delivered
   level: both). Status on pins nobody armed is cleared and counted, not delivered.
4. **The ARM programs only what is the ARM's.** CPRMAN's PLLs and channels are read, never
   written (the firmware set them and the VPU, SDRAM and core run from them); the ARM's
   generators are programmed by the manual's sequence (stop, wait BUSY, DIV, SRC and MASH,
   then ENAB alone). Clocks and power domains the firmware owns go through the property
   channel (`set_clock_rate`, `set_power_domain`), whose answers are checked: the id
   echoed, the device existing, the state reached.
5. **Board detection is the firmware's revision code**, decoded and checked against the
   tree's compatibles and the CPU's MIDR, and against the board a composition was built
   for: another SoC is refused, another board with the same SoC runs and says so (the Zero
   2 W image runs on QEMU raspi3b). The OTP is read through the firmware's customer-OTP
   tag; the raw OTP registers have no public description and are not driven.
6. **The framebuffer is accepted only as asked.** One message sets sizes, depth, order and
   offset, allocates and reads the pitch; anything not as requested, a layout that does
   not hold the screen, a buffer outside the VideoCore's 1 GiB or inside the ARM's memory
   is refused and the buffer given back. The bus alias is dropped for the ARM's physical
   address.

## Consequences
- The GPIO contract suite runs against a register model of the block (`gpio_model.hpp`);
  QEMU checks levels and the function select only. Edges, pulls and pads wait for the
  silicon (phase 15).
- A composition that needs a toggle uses `write(!read())` itself and owns its atomicity.
- The firmware model (`firmware_model.hpp`) is written from the property interface and
  carries faults QEMU cannot produce; QEMU's gaps (no SET_CLOCK_RATE effect, no
  GET_POWER_STATE, constant temperature, zero serial) are listed in the driver's README.
- Raw OTP access, PLL programming and the firmware-owned generators stay out until a
  composition needs them.
