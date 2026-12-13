# skyworks

Status: experimental (0.1.0). Decisions 0025, 0036, 0086.

Skyworks (formerly Silicon Labs) timing parts on I2C, as the GPSDO HAT uses them: the
Si534x clock generator, an Si5340B on the HAT, which makes the ensemble outputs from the
OCXO and steers them by stepping its output divider's numerator. A header-only driver over
a `serial-bus` endpoint; nothing here knows a board, and the frequency plan (the register
list) is the composition's, exported from ClockBuilder Pro.

- Bring-up in the order the reference manual requires: DEVICE_READY, IO_VDD_SEL, the
  identity, the preamble and its 300 ms, the register list, the soft reset and
  postamble, lock; each a step a cooperative caller can run on its own.
- Paged register access with bursts, the page written only when it changes.
- Phase-continuous frequency steps through an N divider's numerator (`dco`).

Untrusted input: the synthesizer's register bytes (DEVICE_READY, identity, status, divider values), fuzzed by `skyworks_si534x_fuzz`
Footprint gate: `skyworks_footprint`

## Where it lives, and why
`hal/skyworks`, a driver component named for the vendor, as `hal/arm` and `hal/cadence`
are: it names a device and its registers (decision 0025: `hal/`, kind `driver`) but no OS
or MCU, taking its bus through the `serial-bus` concepts (decision 0036). The HAT's
other parts are in `hal/ti` and `hal/sciosense`. The register model is
`tests/si5340_model.hpp`.

## API
`vtr/skyworks/si534x.hpp` (`vtr::skyworks::si534x`):
- `synth<I2c, Delay>(bus, delay, options, timing)`: `wait_ready()`, `select_io_3v3()`,
  `identify()` (`wrong_id` unless PN_BASE is `options::part`), `preamble()`,
  `write_registers(list)`, `postamble()`, `wait_lock()`, `clear_sticky()`, or all of them
  through `bring_up(list)` (the 300 ms through the delay). A step called out of order is
  `sequence` and sends nothing. `read_status()`, `enable_outputs(on)`
  (OUTALL_DISABLE_LOW), `read8`/`write8`.
- The register list (`reg_write{address, value}`) must not write PAGE, DEVICE_READY, the
  resets or the preamble registers, nor clear IO_VDD_SEL on a 3.3 V host:
  `list_writable` checks, and a list that fails is refused whole (`out_of_range`).
- N dividers: `read_divider(n)`, `check_dco(n)` (a fractional grade, N_PIBYP clear),
  `write_numerator(n, num)` (the six NUM bytes in one burst, then Nx_UPDATE only if the
  burst succeeded).
- `dco<Synth>::open(synth, n, max_offset)`: the divider's nominal; `set_offset(y)` makes
  the output nominal x (1 + y) through NUM' = NUM / (1 + y), rounded, and returns the
  offset applied; `set_numerator`, `resolution()` (about 1 / NUM, 7e-13 for the HAT's
  plan), `known()` (false after a failed update until the next success).
- `i2c_address(a1, a0)`: 0x74 on the HAT.

## Files
- `include/vtr/skyworks/si534x.hpp`: registers, bring-up, status, N dividers and `dco`.
- `tests/si5340_model.hpp`: the Si5340 register model.

## Register model
`model::si5340`: 16 pages of 256 registers, PAGE at 0x01 and DEVICE_READY at 0xFE on
every page, auto-increment wrapping within the page; identity Si5340B rev D (settable);
DEVICE_READY after 12 ms. It counts every access before DEVICE_READY, every write before
IO_VDD_SEL, preamble values for the wrong revision, list writes within 300 ms of the
preamble, and a soft reset or postamble out of order. SOFT_RST calibrates and relocks
(SYSINCAL, LOL, their sticky copies cleared by writing 0). N dividers are staged and made
active by Nx_UPDATE or N_UPDATE; N0's output (Fvco 14 GHz, N0 = 700, R0 = 2: 10 MHz)
integrates its phase over simulated time, and every numerator made active is recorded.
Faults: never ready, never locked, another part, grade or revision, a bypassed phase
interpolator, NAKs.

## Ownership, cancellation, allocation
Nothing is allocated. The driver holds pointers to its endpoint and delay; a `dco` holds
a pointer to its `synth`, which must outlive it. Every call is synchronous.

## Limits and frames
Bursts of at most 32 bytes. Waits: DEVICE_READY at most `ready_max_us` (20 ms) /
`poll_us` + 2 polls, lock at most `lock_max_us` (500 ms) / `poll_us` + 2, the preamble's
300 ms once in `bring_up`. A bus error ends a wait at once. No coroutines.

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

## Not supported
- NVM programming (the HAT loads registers at every boot), FINC/FDEC stepping (the DCO
  writes numerators directly, RM 6.1.2), denominator steps, M-divider DCO, input
  switching and the Si5341's extra outputs beyond the register list.

## Datasheet questions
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

## Verification
- `skyworks_test`: the I2C address; `bring_up` in order and on time (nothing before
  DEVICE_READY, IO_VDD_SEL before any other configuration write, the list after 300 ms,
  soft reset then postamble, locked, sticky flags cleared); bursts and page writes
  counted; never ready (untouched, bounded), another part, an old revision's values,
  never locked (bounded), absent; lists that would undo bring-up refused whole; steps out
  of order refused before the bus; the page forgotten after a bus error; outputs on and
  off; status and sticky flags; divider reads; a numerator write made active whole; a
  numerator write cut at every byte never made active; a DCO offset's frequency and its
  phase (+1e-7 for 1 s gains one 10 MHz cycle) and the numerators made active (nominal,
  stepped, nominal); negative offsets and the bound; DCO refused on a bypassed divider
  and an integer grade; a failed update's `known()`.
- `skyworks_si534x_fuzz`: a synthesizer whose every byte and acknowledgement comes from
  the input; bring-up within its bound of waits, DCO offsets within their bound, and no
  update written after a failed numerator burst.
- Mutations (`tools/mutate.py`, each killed by `skyworks_test`): listed in the commit
  message that added them.

## Benchmarks
See `skyworks_bench` (bring-up steps with a 400-write list, one DCO step, over a bus that
answers at once). First numbers: not yet taken on a quiet machine (load 20 to 30 on
2026-12-12).
