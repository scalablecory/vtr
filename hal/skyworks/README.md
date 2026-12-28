# skyworks

Status: experimental (0.1.0). Decisions 0025, 0036, 0086.

Names: target `vtr::skyworks`, include `<vtr/skyworks/...>`, namespace `vtr::skyworks`.

Skyworks (formerly Silicon Labs) timing parts on I2C, as the GPSDO HAT uses them: the
Si534x clock generator, an Si5340B on the HAT, which makes the ensemble outputs from the
OCXO and steers them by stepping its output divider's numerator. A header-only driver over
a `serial-bus` endpoint. It does not compute a frequency plan: the plan (the register
list) is the composition's, exported from ClockBuilder Pro, and nothing here knows a
board. [USAGE.md](USAGE.md) shows it in use.

- Bring-up in the order the reference manual requires: DEVICE_READY, IO_VDD_SEL, the
  identity, the preamble and its 300 ms, the register list, the soft reset and
  postamble, lock; each a step a cooperative caller can run on its own.
- Paged register access with bursts, the page written only when it changes.
- Phase-continuous frequency steps through an N divider's numerator (`dco`).

API: `vtr/skyworks/si534x.hpp` (`vtr::skyworks::si534x`): `synth` (bring-up as separate
steps or through `bring_up`, status, outputs, the N dividers), `list_writable`, `dco`
(offsets from a fractional divider's nominal) and `i2c_address`; the header's opening
comment gives the bring-up order and the frequency step, and each declaration its
contract. A step called out of order is `sequence` and sends nothing. On the HAT the
address is 0x74, and a DCO's resolution is about 7e-13.

Examples: `examples/skyworks_first.cpp` (a chip started and trimmed),
`examples/skyworks_slide.cpp` (the output's edges moved by nanoseconds),
`examples/skyworks_power.cpp` (a chip that lost its power, noticed and started again),
`examples/skyworks_loop.cpp` (started from a program's own loop, and again after a power
loss), `examples/skyworks_faults.cpp` (what each way of failing says),
`examples/skyworks_board.cpp` (on an RP2350's I2C block; compiled for the chip, never run
on one).

Untrusted input: the synthesizer's register bytes (DEVICE_READY, identity, status, divider values), fuzzed by `skyworks_si534x_fuzz`.
Footprint gate: `skyworks_footprint`.

## Files
- `include/vtr/skyworks/si534x.hpp`: `synth`: bring-up, status, N dividers. It includes the
  next two.
- `include/vtr/skyworks/si534x_dco.hpp`: `dco`.
- `include/vtr/skyworks/si534x_registers.hpp`: the registers, the plain types and
  `list_writable`.
- `include/vtr/skyworks/testing/si5340_model.hpp`: the Si5340 register model, for the
  tests of programs that use the part.

### Where it lives, and why
`hal/skyworks`, a driver component named for the vendor, as `hal/arm` and `hal/cadence`
are: it names a device and its registers (decision 0025: `hal/`, kind `driver`) but no OS
or MCU, taking its bus through the `serial-bus` concepts (decision 0036). The HAT's other
parts are in `hal/ti` and `hal/sciosense`.

### Register model
`testing::si5340_model`: 16 pages of 256 registers, PAGE at 0x01 and DEVICE_READY at 0xFE
on every page, auto-increment wrapping within the page; identity Si5340B rev D (settable);
DEVICE_READY after 12 ms. It counts every access before DEVICE_READY, every write before
IO_VDD_SEL, preamble values for the wrong revision, list writes within 300 ms of the
preamble, and a soft reset or postamble out of order. SOFT_RST calibrates and relocks
(SYSINCAL, LOL, their sticky copies cleared by writing 0). `power_on()` takes the power
away for a moment and sets those sticky copies; with `nvm_plan` the chip then locks by
itself. N dividers are staged and made
active by Nx_UPDATE or N_UPDATE; N0's output (Fvco 14 GHz, N0 = 700, R0 = 2: 10 MHz)
integrates its phase over simulated time, and every numerator made active is recorded.
Faults: never ready, never locked, another part, grade or revision, a bypassed phase
interpolator, NAKs. The frequency plan is fixed: a register list changes registers and not
the output's nominal frequency.

## Ownership, cancellation, allocation
Nothing is allocated. The driver holds pointers to its endpoint and delay; a `dco` holds
a pointer to its `synth`, which must outlive it and stay where it is. Every call is
synchronous, and nothing is left in flight to cancel.

## Limits and frames
Bursts of at most 32 bytes. Waits: DEVICE_READY at most `ready_max_us` (20 ms), lock at
most `lock_max_us` (500 ms), each looked for at once, after every `poll_us` and at the end
of its bound; the preamble's 300 ms once in `bring_up`. A bus error ends a wait at once.
`dco::open` takes a bound below 1e-3. No coroutines.

## Known hazards
- **bring_up blocks for over 300 ms.** The preamble's wait goes through the delay. A
  cooperative composition runs the steps itself and sleeps between `preamble` and
  `write_registers`.
- **A DCO step's update can fail after its numerator went in.** The numerator sits in
  the staging registers; the output keeps the old one, or (if the update reached the
  device and only its acknowledgement failed) has the new one. `dco::known()` is false
  until a later call succeeds; the caller (the ensemble outputs, L6) rewrites.
- **The page after a soft reset is assumed unknown.** The RM does not say whether
  SOFT_RST resets PAGE; the driver writes PAGE again after it.
- **A chip that lost its power is noticed by the next step, not at once.** `check_running`
  is the look: DEVICE_READY, then the sticky SYSINCAL, which every start of the chip sets.
  A DCO step and `dco::open` take it first, and give `restarted`. Nothing else does:
  `loaded()` stays true, and `read8` and `write8` go to whatever page the chip is on. A
  program that seldom steps calls `check_running` regularly. A supply that fails within a
  step, after the look (0.3 ms at 400 kHz), is found by the next one. And whoever clears
  the sticky flags without looking at them hides the start for good.
- **Steps of your own end with `clear_sticky`.** Without it the flags of the start itself
  are up, and `check_running` says `restarted` each time.
- **`dco::open` takes the divider as it finds it.** Opened while an offset is applied (the
  program restarted and the chip did not), or after a numerator write that failed part of
  the way, it takes what the registers hold for the nominal. Bring the chip up first, with
  a list that holds the divider.
- **The board can keep the outputs off.** `enable_outputs` writes the register; with the
  OEb pin high no output runs, and nothing here reads the pin.

### Datasheet questions
- **The preamble's other writes.** RM 7.2 gives new values for 0x0B24 and 0x0B25 only;
  the driver writes the rest of RM 7.1's preamble (0x0502, 0x0505, 0x0957, 0x0B4E)
  unchanged, as ClockBuilder Pro's Rev D exports do. Whether a Rev D export's postamble
  also writes 0x0514 (seen in some exports) is open: such a write can go in the list.
- **DEVICE_REV for Rev D.** RM 7.2 says DEVICE_REV 0x02 or higher takes the new values,
  while Table 14.97 numbers revisions from 0 = A, which would make D 3. The driver uses
  the new values for 2 and up, as RM 7.2 says.
- **Nx_NUM's width.** Table 14.160 gives 44 bits; Table 14.163 calls N1 to N3 "48-bit".
  The driver refuses numerators past 44 bits.
- **FSTEPW's sign.** Table 14.169 says the step word is "added (FDEC) or subtracted
  (FINC)"; section 6.1.1 says FINC raises the frequency. Both agree with f = Fvco DEN /
  (R NUM); the driver does not use FINC/FDEC.
- **Reads.** RM Figure 8.5 shows the register address written and stopped before the
  read; the driver does that (two transactions), not a repeated START.

## Not supported
- NVM programming (the HAT loads registers at every boot), FINC/FDEC stepping (the DCO
  writes numerators directly, RM 6.1.2), denominator steps, M-divider DCO, input
  switching and the Si5341's extra outputs beyond the register list.
- Reading a ClockBuilder Pro export: the program holds the plan as a list of registers.

## Verification
- `skyworks_test` (27 cases): bring-up in order and on time and what each way of failing
  returns; register lists refused whole; steps out of order; pages and bursts; status and
  outputs; divider reads and writes, torn ones never made active; a chip that lost its
  power, noticed whatever page the driver believes; a DCO offset's frequency and phase,
  its bound and its refusals. Case by case: [tests/README.md](tests/README.md). That a real
  chip's start leaves the sticky SYSINCAL up is from the manual, not seen (phase 15b).
- `skyworks_si534x_fuzz`: a synthesizer whose every byte and acknowledgement comes from
  the input; bring-up within its bound of waits, DCO offsets within their bound, and no
  update written after a failed numerator burst.
- The mutation specs, each killed by `skyworks_test`, are in `tests/mutations.json`.

## Benchmarks
`skyworks_bench` (over a bus that answers at once): bring-up steps with a 400-write list
21.2 ns, one DCO step (`write_numerator`, then without `check_running`) 1.7 ns.
2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), linux-clang
(clang 20, optimized), under the measurement lock on a quiet machine (1-minute load 0.99
to 1.14, no other work), `tools/bench/collect.py --runs 5 skyworks_bench`, fastest median
of five.
