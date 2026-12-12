# gpsdo-hat: a GPSDO HAT for the Raspberry Pi

- Status: active
- Started: 2026-12-12, from bd1ddbe3
- Worktree: ~/.worktrees/vtr/gpsdo-hat

## Request
2026-12-12, the owner: "I want to develop a GPSDO HAT for a Raspberry Pi. It will use
the code in this repo when possible. The BOM I have currently is incomplete: GNSS chip:
Quectel LC99T. OCXO: CTI OSC5A2B02. I need to solidify the feature set and rest of the
BOM."

The owner's behaviour statement, closely paraphrased:
- Combine the GNSS PPS, the OCXO and every free-running input into one clock that is
  "something better than just picking the best clock".
- Calculate ADEV, TDEV and the like to characterize every PPS and clock input, and use
  that in the derived clock. Discipline the onboard OCXO; do not leave it free-running.
- Use PLLs, digital counters and the like to measure each input to sub-nanosecond levels.
- Forward the GNSS NMEA output on the UART and add the GPSDO's own messages.
- Give the GPSDO "some protocol that lets it say to the Pi, 'PPS was at your clock X'",
  so the Pi can compare its interrupt timestamp with where the GPSDO measured the edge
  on the Pi's own clock.

Settled in the same conversation (the owner's answers, 2026-12-12):
- Three tiers of signal: "ensemble clock VS steered OCXO vs GNSS raw -- i like that
  distinction". The OCXO is steered ("i want to discipline the OCXO").
- Ensemble 10 MHz: "physical and reported".
- Measurement core: "go with your recommendation" (an RP2350 clocked from the OCXO, with
  discrete time-to-digital converters).
- Raspberry Pi models: "3B, 4B, 5".
- Size: "strict hat outline, we can trim the external PPS and 10MHz in from v1".
- "add an onboard TCXO too".
- "lets put together an ad-hoc plan doc for this".

## Scope
The branch designs the HAT and builds the parts of its firmware that can be tested on a
development machine. It follows the owner's standing direction that physical hardware is
last (phase 15): nothing here needs the board.

It will:
- write the hardware profile `design/hardware/gpsdo-hat.md` (block diagram, clock tree,
  bill of materials with the reason for each part, error budget, RP2350 pin map, the
  40-pin header map, floorplan) and a decision record for the architecture;
- extend the `time/` libraries where the HAT needs more than the standalone profile
  (decision 0032, `design/hardware/gpsdo.md`) does: more than three clocks in the
  ensemble, sub-tick capture, a two-DAC actuator, the ensemble outputs;
- add the receiver and host protocols (parsers fuzzed, as every parser is);
- add a simulated twin of the HAT in `clocksim`, and register models for its devices.

It will not:
- draw the schematic or lay out the board (open question 1);
- build, populate or measure a board (phase 15);
- implement NTP or PTP (the Pi serves them; phase 13 owns the protocols);
- edit `PLAN.md` or the phase files.

Overlap with the roadmap:
- Phase 13 (precision time: PPS, oscillator support, simulated twin). The capture,
  ensemble and actuator work here is the same kind of work for a second hardware
  profile.
- Phase 15 (hardware): the RP2350 item, and a new board to bring up.
- Decision 0032 and `design/hardware/gpsdo.md` describe the standalone GPSDO (STM32H7
  class, Ethernet, its own NTP and PTP). The HAT is a second profile, not a replacement:
  it has no Ethernet, more inputs, a time-to-digital converter and a host computer.

## The device, as settled

### Signals
| Tier | Signal | Where | Notes |
|---|---|---|---|
| GNSS raw | PPS | SMA, GPIO | The receiver's output, untouched; its quantization error is reported if the receiver gives it |
| Steered OCXO | 10 MHz | SMA, GPIO | Steered through the control pin for frequency: the low-noise output |
| Steered OCXO | PPS | GPIO (SMA if it fits) | The divided 10 MHz, no trim. Added by decision D3 |
| Ensemble | PPS | SMA, GPIO | Divided from the OCXO, placed by a delay trim, read back through a converter channel |
| Ensemble | 10 MHz | SMA, GPIO | From a synthesizer clocked by the OCXO; its offset from the OCXO is also reported |
| Inputs, v1 | Pi clock | GPIO | The Pi's general-purpose clock output, measured |
| Inputs, v1 | TCXO | on board | Free-running third oscillator |
| Inputs, v1 | GNSS 10 MHz | on board | The LC99T's `CLK_OUT`: the receiver's clock again, not an independent one |
| Inputs, later | External PPS, external 10 MHz | footprints only in v1 | Measured, characterized and weighted when populated |
| Data | UART | GPIO | NMEA forwarded, with the GPSDO's sentences added |
| Data | I2C or SPI | GPIO | Configuration, stability tables, timestamps |

### Why the steered OCXO and the ensemble differ
Removing a known phase error from the OCXO costs frequency error, the actuator is
imperfect, and the loop is slow on purpose so that GNSS noise does not reach the
oscillator. So the OCXO output is optimized for frequency (never bent to fix phase) and
the ensemble outputs carry time: the estimator's current correction is applied at the
output, not to the oscillator. With only GNSS and the OCXO connected the two differ by
the servo's tracking error; the gap is large in warm-up, in holdover recovery, or with a
good external reference.

### Parts known so far
| Part | Facts that drive the design | Source |
|---|---|---|
| Quectel LC99T (IA) | L1 and L5; 1PPS < 13.6 ns at 1 sigma, jitter +/- 6.5 ns; `CLK_OUT` 10 MHz +/- 0.05 ppm; 3.0 to 3.6 V; UART only; ST PSTM messages; 22.4 x 17.0 x 3.3 mm. Per-pulse quantization error: not yet known (item R1) | Quectel hardware design V1.0 |
| CTI OSC5A2B02 | 5.0 V +/- 5%; <= 600 mA at start, <= 250 mA steady; HCMOS, VOH >= 4.5 V, 15 pF load; control 2.0 +/- 2.0 V, about 1 ppm/V (-2 to -1 ppm at 0 V, +1 to +2 ppm at 4 V), linearity < +/- 10%, input >= 100 kohm, modulation bandwidth > 10 kHz; short-term <= 0.05 ppb/s; +/- 10 ppb over 0 to 75 C; +/- 2 ppb for a +/- 5% supply change; aging <= 0.5 ppb/day; phase noise -80 dBc/Hz at 1 Hz, -150 at 10 kHz; 25.4 x 25.4 x 12.5 mm; no reference output (the pin named Vref is the control input) | Datasheet scan (DL6GL copy) |
| Raspberry Pi 5 | The RP1 I/O controller has its own 50 MHz crystal, so its clock output is not the clock behind the Linux system time | bcm2712 device tree patches |

The OCXO units on the market are salvage, about 20 years old; ten units measured by one
builder needed 1.69 to 2.68 V to reach 10 MHz. One hobbyist sheet lists the part as a
sine output; the datasheet says HCMOS. Both are checked on the bench (phase 15).

### Consequences already drawn
- **Control voltage.** 1 uV on the control pin is 1e-12. One DAC across 4 V is too
  coarse (16 bits: 6e-11 a step; 20 bits: 4e-12), so the control voltage is the sum of a
  coarse DAC (centres the unit, follows aging, heavily filtered) and a fine DAC
  attenuated to about +/- 20 ppb (about 6e-13 a step at 16 bits, before dither), with a
  low-pass filter at the pin and a low-noise reference.
- **Supply.** A 50 mV sag on the Pi's 5 V rail is about 4e-10, so the OCXO gets its own
  regulated rail (boost, then a low-noise linear regulator).
- **Temperature.** About 1e-10 per degree, above a Pi whose processor and fan cycle: a
  temperature sensor at the OCXO and feed-forward are worth more than converter
  resolution.
- **Measurement.** A coarse counter on OCXO cycles plus a converter to the next OCXO
  edge for PPS inputs. 10 MHz inputs are compared over many edges a second, not divided
  to one edge. The board cannot measure the OCXO's short-term stability better than its
  quietest other clock allows; the TCXO makes the three-cornered hat possible.
- **TCXO frequency.** Not 10 MHz, so the two oscillators do not pull on each other and
  coupling cannot pass for agreement.
- **Pi clock.** On the 3B and 4B the measurement cross-timestamps the system clock. On
  the 5 it measures the RP1's clock. Every model keeps interrupt timestamps with a
  minimum-latency filter as the fallback.

## Work items

### Research (each ends in a section of the hardware profile, with its sources)
- [ ] R1. LC99T protocol: per-pulse quantization error, position hold and survey,
      T-RAIM, PPS configuration, what `CLK_OUT` is (disciplined or synthesized, its
      jitter), raw measurements.
- [ ] R2. Pi clock output: on the 3B and 4B, that it can be taken from the crystal with
      an integer divider and shares the crystal with the system timer; on the 5, which
      clock the RP1 output follows and whether the Ethernet timestamp clock is the same
      one.
- [ ] R3. Time-to-digital converter and channel plan: part, channels (GNSS PPS, GNSS
      10 MHz, ensemble PPS read-back, Pi clock, TCXO, two spare), multiplexing, and the
      method for 10 MHz comparisons (edge averaging or a digital dual mixer).
- [ ] R4. Synthesizer for the ensemble 10 MHz: candidates, step size, and close-in noise
      against the OCXO's.
- [ ] R5. Control-voltage chain: the two DACs, the reference, the summing network and
      filter, with a noise budget in fractional frequency.
- [ ] R6. Power: the OCXO rail, the budget on each Pi model, start-up current.
- [ ] R7. TCXO: part and frequency, chosen on short-term stability and hysteresis.
- [ ] R8. Signal conditioning: the buffer at the OCXO pin, fan-out, 50 ohm drivers, the
      delay trim for the ensemble PPS, gating of the header's 10 MHz, antenna bias and
      short protection, the footprints for the external inputs.
- [ ] R9. Floorplan on the HAT outline (65 x 56 mm): what fits, which connectors are SMA
      and which smaller, the height of the OCXO.

### Design documents
- [ ] D-1. `design/hardware/gpsdo-hat.md`: the hardware profile.
- [ ] D-2. Decision record (proposed): the three tiers, the measurement core, the
      two-DAC control, against the alternatives discussed (a free-running OCXO with a
      synthesizer; an FPGA converter; one wide DAC).
- [ ] D-3. The host protocol: the sentences added to NMEA, the binary channel, and the
      cross-timestamp message ("PPS n was at your clock cycle c plus fraction f").
- [ ] D-4. The Pi side: a PTP hardware clock driver or a daemon feeding chrony; decided
      after R2.

### Libraries and firmware (the `new-library` gates and `plan/rules.md` apply)
- [ ] L1. Receiver protocol: NMEA and PSTM parser and framer, with its fuzz target.
- [ ] L2. Host protocol codec (D-3), with its fuzz target.
- [ ] L3. Capture: coarse count plus converter reading to exact phase, with converter
      calibration; extends `gpsdo/pps.hpp`.
- [ ] L4. Ensemble of N clocks: `gpsdo/ensemble.hpp` is fixed at OCXO, TCXO and GNSS.
      Inputs come and go, each is characterized from its own record, and inputs that
      share a source (a PPS and a 10 MHz from one box; the receiver's PPS and
      `CLK_OUT`) or are correlated with GNSS (another GPSDO) are declared so.
- [ ] L5. Two-DAC actuator in `servo`: the fine DAC steers, the coarse DAC recentres
      without a frequency step.
- [ ] L6. Ensemble outputs: the PPS delay trim closed on its read-back, and the
      synthesizer's control.
- [ ] L7. Device drivers against register models: the converter, the DACs, the
      synthesizer, the temperature sensor.
- [ ] L8. Simulated twin in `clocksim`: the HAT's clocks, converter noise, control
      voltage chain and temperature, closed loop, in ctest with fixed seeds.
- [ ] L9. RP2350 composition on the constrained profiles (`qemu-cortex-m`,
      `qemu-riscv32`); the chip is phase 15.

## Decisions
Decided on the branch (the owner's standing delegation for ad-hoc work); none is a
decision record yet (D-2).
- D1. The Pi 5 gets the RP1-clock measurement and the interrupt fallback, not a
  different mechanism for the system clock. Revisit after R2 if the RP1 clock turns out
  to be the Ethernet timestamp clock, which would make it the more useful one for PTP.
- D2. The external PPS and 10 MHz inputs keep their measurement channels and get
  unpopulated footprints in v1, so adding them is a population change.
- D3. A plain OCXO PPS is added to the outputs: the divider exists anyway, and the
  frequency tier then has a PPS of its own.
- D4. The outputs are named GNSS, OCXO and ensemble. "Raw" and "disciplined" are not
  used, since both the OCXO and the ensemble are disciplined.
- D5. The LC99T's `CLK_OUT` is routed to a measurement channel.

## Changes to shared rules
None so far.

## Open questions
1. Who draws the schematic and lays out the board, and in which tool? The branch stops
   at the hardware profile, bill of materials and floorplan unless told otherwise.

## Log
- 2026-12-12: The request and a design conversation. Settled the three tiers, the
  measurement core, the Pi models, the size and the TCXO (see Request). Read the LC99T
  hardware design guide and the OSC5A2B02 datasheet scan; found that the Pi 5's RP1 has
  its own crystal. Not found: the LC99T's quantization error (R1); an original CTI
  datasheet (the scan is a reseller's copy). Branch and plan document created.
