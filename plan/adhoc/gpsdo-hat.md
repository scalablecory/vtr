# gpsdo-hat: a GPSDO HAT for the Raspberry Pi

- Status: merged (03e39a1a), incomplete, at the owner's request (2026-12-12)
- Open items: carried into [phase 13e](../phase-13e-gpsdo-hat.md) under the same ids,
  with "Resume here"'s loose ends; the unchecked boxes below are kept as the record.
  Decisions D-numbered here are the branch's own; its records 0064 and 0065 were
  renumbered 0086 and 0087 in the merge.
- Started: 2026-12-12, from bd1ddbe3
- Worktree: ~/.worktrees/vtr/gpsdo-hat

## Resume here (status at the pause, 2026-12-12)
Nothing was running when the session paused: every agent and every build had stopped.
The branch `gpsdo-hat` is committed and clean, except for the generated
`hardware/gpsdo-hat/gpsdo-hat.kicad_pcb`, which is regenerated (see the board below).
Nothing has been pushed, and nothing has been merged into `main`.

### Where each item stands
- **Done:** R1 to R8, D-1 to D-3, B1, F1, U1, U7.
- **Landed but partial** (each entry below says what it lacks): L1 to L5, L7, L8, F2,
  F3, F4. None has had its fresh-session adversarial review, so none can be ticked.
  Benchmark numbers were all taken at load 12 to 60 and need a quiet machine.
- **On a branch, not merged: L6** (ensemble outputs), branch `ghat-outputs`, last
  commit b95a21ac.
  - What passes:
    - the controller `gpsdo::ensemble_outputs`;
    - its adapter onto the firmware's `outputs_controller` seam;
    - a seam fix: read-backs were cleared before the controller saw them;
    - two firmware-twin cases: 10 MHz 12.1 ps and PPS 12.3 ps rms (theory 13.9 ps);
    - 12 of 12 plus 23 mutations killed.
  - Next step: in `~/.worktrees/vtr/ghat-outputs`, run `tools/check.py gate
    rp2350-gpsdo-hat`, then `gate gpsdo`, then `gate clocksim` (in the background, one
    after another). Fix and commit, then merge into `gpsdo-hat` and record L6 below.
  - Still partial after that:
    - The image uses `no_outputs`: no Si5340 or PIO-placer board driver yet.
    - The read-back channels run linear in the twin.
    - A stuck synthesizer faults repeatedly.
    - No benchmark yet.
- **Not started:**
  - R9 (floorplan: written into the profile, not ticked);
  - D-4 (Pi side: a PTP clock driver or a chrony feed; decide first);
  - B2 (BOM sourcing, second sources, prices, OCXO incoming test);
  - B7 (board review) and B8 (fab outputs);
  - F5 (the image on QEMU);
  - U2 (needs Quectel's guide, see Open questions), U3 to U6, U8, U9.
- **Board items:** B3, B4, B5 and B6 are in progress; see the board below.

### The board (B3 to B6), and how to carry on
- **Schematic:**
  - 402 parts. `build.py sch`: ERC 0 errors, 0 warnings; 256 nets, 0 differ.
  - `build.py bom`: 391 BOM parts on 123 lines, none missing a field. Four lines are not
    stocked by LCSC: the header, the REF7040, the LC99T and the OCXO.
  - The generated KiCad schematic, symbols and footprints are committed (c481c643, D15).
- **Stackup:** six layers, JLC06161H-1080 (D16). The 50 ohm line is 0.13 mm,
  computed; confirm it in JLCPCB's calculator before ordering. B5's text below still
  says four layers; the profile is current.
- **Placement:** `gen/board.py` packs both sides on grids (D14). All 406 footprints
  fit, 284 underneath.
- **Routing:** not done. Every route before 9e2cca54/d65b042e ran without the net
  classes: KiCad's DSN export put every net at 0.2 mm track and 0.2 mm clearance, which
  cannot leave a 0.4 mm-pitch QFN. That, not the layer count, is why those runs stalled.
  - With the classes applied, Freerouting's fan-out left 29 pins unrouted after its
    first pass (142 before). It had just entered the main routing stage (539 items)
    when the pause stopped it.
  - To carry on: `cd hardware/gpsdo-hat && python3 build.py pcb --passes 40` in the
    background. It takes about 25 minutes to place, about 12 to fan out, then the routing
    passes. Then `build.py drc` (it must report 0 violations, 0 unconnected, 0
    footprint errors) and `build.py render`.
  - `board.py` refuses a DSN that lacks the Power and RF50 classes.
- **Still open in B6:**
  - Pours for VBUS and the TPS2121 output to the boost (up to 1.8 A).
  - Stitching vias along the 50 ohm line.
- **For B7, the board review:**
  - Check the underside clearance over the Pi 5's cooler (D14) against a measured
    Pi 5 with its cooler and the spacers.
  - Check the computed 50 ohm width.
- **Traps found here:**
  - The Flatpak KiCad cannot see `/tmp`: use `~/.cache` for its probes.
  - Freerouting sends analytics unless told not to; `build.py` passes the flags and
    `~/.config/freerouting/freerouting.json` turns them off (decision 0087).
  - Freerouting's fan-out did not converge without the classes; it is capped at two
    passes (`--router.fanout.max_passes=2`).
  - A KiCad process that built a board keeps that board's empty project: the DSN is
    exported from a second process (`board.py --export`).
  - Software renders at high quality hang; `build.py render` uses basic quality with a
    timeout.

### Software: open items carried forward
- **Firmware (F3) not composed yet:**
  - the cross-timestamp messages (`cross`/`$PVTRX`) and the marker input;
  - host commands (`$PVTRC`, `config`);
  - the USB supply check before the OCXO starts (needs an RP2350 ADC driver);
  - a watchdog.
- **Firmware twin (F4):**
  - The rule that ratio learning runs only in warm-up and lock is untested: its mutation
    survives because the twin's DAC gain error is too small to show it.
  - The Pi clock is not modelled.
- **Library follow-ups:**
  - gpsdo's default `cusum_h = 8` false-alarms about 9 times a day. The firmware uses
    15; change the library default.
  - A real `linux-fuzz` campaign for hatproto (only its seeds have run).
  - Datasheet questions are listed in each component's README: AS6500, Si534x, the
    RP2350's PIO timing, and the LC99T's qErr sign. They stay open until the bench
    (phase 15) or the vendors answer.

### Sub-branches and worktrees
Merged into `gpsdo-hat`, with no commits left; their worktrees in `~/.worktrees/vtr/`
can be removed:
- `ghat-sch-power`, `ghat-sch-clock`, `ghat-sch-gnss`, `ghat-sch-mcu`
- `ghat-nmea`, `ghat-proto`, `ghat-capture`, `ghat-ensemble`, `ghat-efc`
- `ghat-drivers`, `ghat-twin`, `ghat-rp2350`, `ghat-firmware`, `ghat-reduce`

Not merged: `ghat-outputs` (L6, above).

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
- "as part of the plan, the agent will need to find the correct BOM and then draw the
  PCB."
- "and the RP2350 will be running VTR."
- "the HAT also needs a way to update its GNSS (if it is flashable), and a way to flash
  its RP2350."
- "a usb-c can be added to allow flashing independent from the hat being on a pi".

## Scope
The branch designs the HAT down to a board that can be ordered: the bill of materials,
the schematic and the PCB layout, all drawn by the agent (the owner's direction,
2026-12-12). It also builds the parts of the firmware that can be tested on a
development machine. It follows the owner's standing direction that physical hardware is
last (phase 15): nothing here needs a built board.

It will:
- write the hardware profile `design/hardware/gpsdo-hat.md` (block diagram, clock tree,
  bill of materials with the reason for each part, error budget, RP2350 pin map, the
  40-pin header map, floorplan) and a decision record for the architecture;
- fix the complete bill of materials: every part by manufacturer part number, with its
  datasheet, the reason it was chosen over the alternatives, a second source or the
  note that there is none, and its availability and price when chosen;
- draw the schematic and the PCB in KiCad under `hardware/gpsdo-hat/` (decisions D6 and
  D7), clean under the electrical and design rule checks, and produce the fabrication
  outputs;
- extend the `time/` libraries where the HAT needs more than the standalone profile
  (decision 0032, `design/hardware/gpsdo.md`) does: more than three clocks in the
  ensemble, sub-tick capture, a two-DAC actuator, the ensemble outputs;
- add the receiver and host protocols (parsers fuzzed, as every parser is);
- add a simulated twin of the HAT in `clocksim`, and register models for its devices.

It will not:
- order, build, populate or measure a board (phase 15). Sending the fabrication files
  to a manufacturer is outward-facing and needs the owner's go-ahead;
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
The research notes, with a source for every fact, are in
`design/hardware/gpsdo-hat-research/`; the choices are in the hardware profile and
decision 0086.
- [x] R1. LC99T protocol: per-pulse quantization error, position hold and survey,
      T-RAIM, PPS configuration, what `CLK_OUT` is (disciplined or synthesized, its
      jitter), raw measurements. `r1-lc99t.md`: `$PSTMPPSDATA` carries the quantization
      error; `$PSTMPPS,2,...` sets timing mode, survey, T-RAIM and delays. Not
      published: how `CLK_OUT` is made and its noise. The sawtooth's sign and which
      pulse it belongs to are for the bench (phase 15).
- [x] R2. Pi clock output: on the 3B and 4B, that it can be taken from the crystal with
      an integer divider and shares the crystal with the system timer; on the 5, which
      clock the RP1 output follows and whether the Ethernet timestamp clock is the same
      one. `r2-pi.md`: yes on the 3B and 4B (integer mode; the arch counter runs on the
      same crystal); on the 5, GPCLK and the Ethernet PTP clock share RP1's 50 MHz
      crystal.
- [x] R3. Time-to-digital converter and channel plan: part, channels (GNSS PPS, GNSS
      10 MHz, ensemble PPS read-back, Pi clock, TCXO, two spare), multiplexing, and the
      method for 10 MHz comparisons (edge averaging or a digital dual mixer). Two
      AS6500s with edge pickers; the dual mixer is left for later.
- [x] R4. Synthesizer for the ensemble 10 MHz: candidates, step size, and close-in noise
      against the OCXO's. Si5340: its close-in noise follows the OCXO inside a 1 MHz
      loop.
- [x] R5. Control-voltage chain: the two DACs, the reference, the summing network and
      filter, with a noise budget in fractional frequency. Two DAC8830s on one REF7040,
      summed 1:100; about 6.6e-13 p-p at the pin.
- [x] R6. Power: the OCXO rail, the budget on each Pi model, start-up current. Hardware
      profile, "USB-C and power".
- [x] R7. TCXO: part and frequency, chosen on short-term stability and hysteresis.
      SiT5356 at 12 MHz (the XIN mux needs 12 MHz).
- [x] R8. Signal conditioning: the buffer at the OCXO pin, fan-out, 50 ohm drivers, the
      delay trim for the ensemble PPS, gating of the header's 10 MHz, antenna bias and
      short protection, the footprints for the external inputs. No delay line
      (synthesizer phase and a flip-flop instead); U.FL footprints for the external
      inputs.
- [ ] R9. Floorplan on the HAT outline (65 x 56 mm): what fits, which connectors are SMA
      and which smaller, the height of the OCXO.

### Design documents
- [x] D-1. `design/hardware/gpsdo-hat.md`: the hardware profile. The RP2350 pin
      assignment follows in B4.
- [x] D-2. Decision record (proposed): the three tiers, the measurement core, the
      two-DAC control, against the alternatives discussed (a free-running OCXO with a
      synthesizer; an FPGA converter; one wide DAC). Decision 0086.
- [x] D-3. The host protocol: the sentences added to NMEA, the binary channel, and the
      cross-timestamp message ("PPS n was at your clock cycle c plus fraction f").
      `design/hardware/gpsdo-hat-protocol.md`; the codec is L2.
- [ ] D-4. The Pi side: a PTP hardware clock driver or a daemon feeding chrony; decided
      after R2.

### Bill of materials and board
The research items choose the parts; these items turn the choices into a board. A check
the tools cannot make (noise, impedance, thermal behaviour) is written `untested` until
phase 15 measures it.
- [x] B1. KiCad installed in the user directory (no system install), with its
      command-line tool; `hardware/gpsdo-hat/README.md` says how to open, check and
      export the project. Done 2026-12-12:
      - KiCad 10.0.9 is installed as a user Flatpak, and Freerouting 2.6.0 in
        `~/.local/opt` with its checksum verified (decision 0087).
      - `build.py` drives both: `sch`, `pcb`, `drc`, `render` and `fab`.
      - An empty board passes DRC with schematic parity, and Freerouting round-trips
        its DSN.
- [ ] B2. Bill of materials, complete: every part of R1 to R8 and every passive, by
      manufacturer part number, with datasheet, reason, second source, availability and
      price, and the total. The OCXO is salvage: the BOM says where units come from and
      what incoming test accepts one.
- [ ] B3. Symbols and footprints for parts the KiCad libraries lack (the LC99T, the
      OSC5A2B02, the converter, the synthesizer), each checked against the datasheet's
      land pattern and pin table, with the check recorded.
- [ ] B4. Schematic, one sheet per function (power, OCXO and control voltage, TCXO,
      GNSS, measurement, synthesizer and outputs, RP2350, header). Electrical rule check
      clean; every pin of every part accounted for; the RP2350 pin map matches D-1.
- [ ] B5. Manufacturer, stackup and design rules: a four-layer stackup with its
      controlled-impedance geometry for the 50 ohm lines, taken from the chosen
      manufacturer's published capabilities. Revised 2026-12-12: six layers,
      JLC06161H-1080 (D16). Done in `gen/board.py` and `gen/project.py` (net classes
      Default 0.15/0.13, Power 0.25/0.15, RF50 0.13/0.2). Open: the RF50 width is
      computed (0.124 mm), not yet checked in JLCPCB's calculator.
- [ ] B6. Layout on the HAT outline with its mounting holes, header position and
      keep-outs: placement from R9, the GNSS front end and the OCXO control node kept
      from the digital and switching parts, unbroken return paths under the clock lines.
      Design rule check clean, no unrouted nets.
      Open within B6 (2026-12-12):
      - Pours for the high-current supplies: VBUS and the TPS2121 output to the boost,
        up to 1.8 A at the OCXO's start, on In2/In3. The Power class routes at 0.25 mm
        (about 1 A), so these paths need the pours.
      - Stitching vias along the 50 ohm line.
      - The board went to six layers (JLC06161H-1080) and the schematic from 478 parts to
        402 (the owner accepted either, 2026-12-12). Placement fits every part, 326 of
        them underneath.
- [ ] B7. Review before the board is called done: the `adversarial-review` skill adapted
      to a board (a fresh session reads the schematic and layout against the datasheets,
      not this checklist), and the owner looks at rendered images of both.
- [ ] B8. Fabrication outputs: Gerbers, drill, position file and the BOM in the
      manufacturer's format, regenerated by one command.

### Libraries and firmware (the `new-library` gates and `plan/rules.md` apply)
- [ ] L1. Receiver protocol: NMEA and PSTM parser and framer, with its fuzz target.
      **Partial:**
      - The adversarial review has not run.
      - There is no real peer: the LC99T is hardware, and hardware comes last.
      - The benchmark has not been measured on a quiet machine.

      What landed 2026-12-12 (merge 01b9f299):
      - The library `vtr::nmea`: a framer, exact field values with no floating point,
        and the RMC, GGA, ZDA, GSA, GSV, GNS and GBS decoders.
      - PSTM support: `$PSTMPPSDATA` (the quantization error kept exact), `$PSTMUTC`,
        `$PSTMPOSHOLD` and the PPS replies, plus the command writers. The writers
        reproduce the LC99T specification's examples byte for byte.
      - Evidence: 73 test cases; 25 of 25 mutations killed; `nmea_stream_fuzz` with 5
        seeds ran 200k inputs clean; `gate nmea` passed.
      - Found in the specification: `$PSTMUTC` counts seconds from 1980-01-06 without
        leap seconds.
      - Not known:
        - which pulse the quantization error applies to, and its sign;
        - how `$PSTMPPSDATA` is filled before a fix (every field is optional).
      - Not supported: tag blocks and typed TRAIM decoders.
- [ ] L2. Host protocol codec (D-3), with its fuzz target. **Partial:**
      - The adversarial review has not run.
      - The fuzzers have only replayed their seeds; no `linux-fuzz` campaign has run.
      - The benchmark was taken at load 12 to 22.

      What landed 2026-12-12 (merge c1ce7ff8):
      - The library `vtr::hatproto`: CRC-32C (slice-by-8), a resynchronizing frame
        decoder that never allocates, every payload type with one encoding per value,
        `config` with unknown keys skipped, and the `$PVTR` formatters and command
        parser.
      - The payload layouts and text field formats are now in the protocol document.
      - Evidence: 48 test cases; 12 of 12 mutations killed; `gate hatproto` passed.
      - Known hazard: noise that looks like a long frame header holds real frames back
        until up to 1036 bytes arrive, so the Pi clocks idle bytes while ATTN is raised.
- [ ] L3. Capture: coarse count plus converter reading to exact phase, with converter
      calibration; extends `gpsdo/pps.hpp`. **Partial:**
      - The adversarial review has not run.
      - Whether the AS6500's channels share one nonlinearity is a bench question.
      - The REFID width is 20 or 24 bits by the datasheet; it is configurable.

      What landed 2026-12-12 (merge c1ef7835): `gpsdo/capture.hpp`.
      - `ref_time` is whole OCXO periods plus a Q32 fraction.
      - The AS6500 result is decoded with the empty-FIFO marker. REFID is extended by
        its own low bits within a coarse window, so an edge on either side of a
        reference edge resolves.
      - Calibration is the code-density test. Frequency inputs are unwrapped with
        refusal and re-anchoring, and channel skew is calibrated.
      - `pps_phase` gains a TDC path with the same misnumbered-edge refusal.
      - Evidence: 13 test cases against a simulated AS6500 (calibration takes the
        worst error from 214.5 ps to 17.9 ps; PPS phase 20.4 ps rms). 16 of 16
        mutations killed. The gate passed except linux-asan, which failed in a test.
        The test was fixed, and the ASan tests pass on the merged branch.
      - Hazard: a calibration table needs about 2.5e7 uncorrelated edges, about a day
        at a few hundred arms a second, so the TCXO picker is armed faster while
        calibrating.
- [ ] L4. **Partial:**
      - The adversarial review has not run.
      - The benchmark numbers are pending a quiet machine.
      - Flicker noise is not modelled.
      - Correlations must be declared; nothing detects them.

      What landed 2026-12-12 (merge of ghat-ensemble):
      - `clock_ensemble<N, G>`: references, oscillators and derived outputs, with
        correlation groups and per-member fault attribution.
      - `characterizer`: pair AVAR, the N-cornered hat, noise fits and weights.
      - Evidence: 14 cases, each against its theory (holdover combination 0.657 of the
        best clock against 0.632 predicted; a 200 ns step attributed in its epoch).
      - 17 of 17 mutations killed; `gate gpsdo`, `stability` and `estimation` passed.
      - All gpsdo tests pass together on the merged branch (linux-clang).

      The item: Ensemble of N clocks: `gpsdo/ensemble.hpp` is fixed at OCXO, TCXO and GNSS.
      Inputs come and go, each is characterized from its own record, and inputs that
      share a source (a PPS and a 10 MHz from one box; the receiver's PPS and
      `CLK_OUT`) or are correlated with GNSS (another GPSDO) are declared so.
- [ ] L5. Two-DAC actuator in `servo`: the fine DAC steers, the coarse DAC recentres
      without a frequency step. **Partial:** the adversarial review has not run, and the
      benchmark was taken at load 45 to 51 and is to be measured again.
      - Landed 2026-12-12 (merge 52f8e0d7): `servo/two_dac.hpp`. The fine compensation of
        a coarse step goes through the coarse path's own filter, so interval-averaged
        frequency is continuous. Steps are sized to an excursion bound, and the
        coarse-to-fine ratio is learned from windows around each step.
      - Evidence: 13 test cases, including a closed loop on clocksim with a 1% ratio
        error (99 recentring steps, 3.5e-11 s from an ideal actuator); 19 of 19
        mutations killed; `gate servo` passed.
      - Not supported (README): online tau, a drifting ratio, and outlier rejection of
        ratio fits.
- [ ] L6. Ensemble outputs: the PPS delay trim closed on its read-back, and the
      synthesizer's control.
- [ ] L7. Device drivers against register models: the converter, the DACs, the
      synthesizer, the temperature sensor. **Partial:**
      - The adversarial review has not run.
      - No benchmark numbers yet (load 20 to 30).
      - The models are written from datasheets. Their open questions are listed in
        each README:
        - AS6500: CFG2, CFG7, CFG13, the REFID width, tPOR.
        - Si534x: the NUM width, the FSTEPW sign, the Rev D postamble extras.
      - No real ClockBuilder register list has been tried.
      - AS6500 overruns are inferred (the chip has no flag).

      What landed 2026-12-12 (merge a3468e8b):
      - `vtr::serial_bus`: SPI and I2C controller concepts, plus simulated controllers
        with fault injection at any byte.
      - `hal/ti` (DAC8830, TMP117), `hal/sciosense` (AS6500 on `gpsdo::decode_result`)
        and `hal/skyworks` (Si534x bring-up and a phase-continuous DCO).
      - Evidence: 71 test cases against register models with NAKs, bus errors, wrong
        IDs, never-ready devices and FIFO faults. Three fuzz targets. 34 of 34
        mutations killed. All four gates passed.
- [ ] L8. Simulated twin in `clocksim`: the HAT's clocks, converter noise, control
      voltage chain and temperature, closed loop, in ctest with fixed seeds.
      **Partial:**
      - The adversarial review has not run.
      - The benchmark was taken at load 21 to 27.
      - Not modelled: the XIN mux and the TCXO during warm-up, the ensemble outputs and
        Pi inputs, supply sensitivity, CLK_OUT in an outage, FIFO and SPI timing.
      - The qErr convention is an assumption until the bench.

      What landed 2026-12-12 (merge 53260270):
      - `clocksim/hat.hpp`: `gpsdo_hat`, driven one second at a time. It models the
        AS6500 channels, the EFC chain and the board's temperature, with faults
        (outage, time jump, stuck converter, OCXO step, temperature step).
      - Closed-loop results from power-on, each against its prediction:
        - lock in 3310 s (3167 s predicted);
        - phase 1.33 ns rms (2.95 ns predicted);
        - ADEV at or below the free OCXO;
        - 20 ns after a 2 h outage (3σ 380 ns);
        - 14.6 ns after a +3 K step (bound 78 ns).
      - 14 of 14 loop mutations fail a named test; `gate clocksim` and `gate gpsdo`
        passed.

      Findings carried into later items:
      - gpsdo's default `cusum_h = 8` false-alarms about 9 times a day at 1 Hz (the
        loop uses 15). The default needs revisiting.
      - `two_dac_actuator` must learn its ratio only in warm-up and lock: pull-in biases
        the fit.
      - An untrained AS6500 table doubles the TCXO channel's 1 s AVAR for about 46 h.

### The RP2350 firmware is a vtr image (the owner's direction, 2026-12-12)
The RP2350 runs vtr: no vendor SDK, no RTOS. The HAT's firmware is a vtr application
composed in `platforms/`, like the M1 web application, on the constrained profile
(decision 0038) and the single-core rule. QEMU has no RP2350 model, so the chip's
peripherals are driven against register models written from the datasheet (the phase
13b method); the chip itself is phase 15.
- [x] F1. RP2350 research, recorded in the hardware profile: the crystal oscillator
      driven by an external 10 MHz clock and the PLLs from it (so the system clock and
      every timer are in the OCXO's domain); edge timestamping by PIO at the system
      clock; the double-precision coprocessor on the Arm cores; boot from flash and
      the image format; the pins and peripherals the HAT uses. `f1-rp2350.md`: XIN
      takes a 10 MHz CMOS clock; PIO resolves 13.3 ns, so the TDCs carry the sub-ns;
      compilers do not emit the DCP (doubles in software are enough at 1 Hz); RP2350B
      for the pin count.
- [ ] F2. `hal/rp2350`: clocks and PLLs, the 64-bit timer, GPIO and pad control, PIO
      (programs for edge capture, the PPS dividers and the coarse placement of the
      ensemble PPS), SPI, I2C, UART and DMA, each with its contract tests against a
      register model. **Partial: the adversarial review has not run, and nothing has
      run on the chip.**

      I2C, UART and DMA landed 2026-12-12 (merge c3857c7b):
      - I2C satisfies `serial_bus::i2c_controller`: NAKs, a bounded abort, a by-hand bus
        clear, stretching and arbitration loss.
      - UART is `arm::pl011` as is, plus the receiver and Pi ports and the
        TS5A23157 switch's ordering rules.
      - DMA: DREQ-paced TDC frames, a PIO-FIFO ring that reports overrun, and the
        RP2350-E5 abort workaround.
      - A timed-out SPI transfer now resets the block, so no queued frame goes out
        later.
      - 53 more mutations killed; the three survivors are explained in the README.
        The gate passed.

      What landed 2026-12-12 (merge 95df70cb):
      - Clocks, with PLL limits checked at compile time. The TCXO-to-OCXO switch goes
        through the ROSC, and the model counts glitches.
      - The 64-bit timer and alarms, and GPIO and pads.
      - PIO: a constexpr encoder in place of pioasm, and a cycle-level model running the
        edge-capture, PPS-divider and PPS-placer programs cycle-exact.
      - SPI master (satisfying `serial_bus::spi_controller`) and the SPI0 slave.
      - Evidence: 66 test cases; 34 mutations killed; `gate rp2350` passed; it
        compiles for the Cortex-M33.
      - Datasheet questions are in the README: PIO pin numbering from GPIOBASE, two PIO
        timing assumptions, autopush with a full FIFO, and the slave prescaler.
      - Hazards:
        - Edge-capture counts wrap every 57 s at 150 MHz.
        - A timed-out SPI transfer leaves frames queued.
        - Inputs with internal pull-downs meet erratum RP2350-E9.
- [ ] F3. The composition root `platforms/rp2350-gpsdo-hat`: boot, the measurement
      loop (captures to the ensemble to the actuators and outputs), the host and
      receiver protocols on their ports, the PPS-time cross-timestamp messages. Links
      in the constrained profile's budget, with a footprint check. **Partial:**
      - Not composed:
        - the cross-timestamp messages (`cross`/`$PVTRX`) and the marker input;
        - host commands (`$PVTRC`, `config`);
        - the USB supply check before the OCXO starts (needs an ADC driver);
        - a watchdog (a panic halts).
      - The ensemble-outputs controller (L6) plugs into the `outputs_controller` seam
        and is not yet merged.
      - Not run anywhere (F5), and the adversarial review has not run.

      What landed 2026-12-12 (merge 0b5cf766):
      - `firmware<hat_board, outputs_controller>`: the measurement loop from captures
        to the DACs, the receiver (`$PSTMPPSDATA`, `$PSTMUTC`), and the host stream
        (`epoch` frames, `$PVTRT`, `$PVTRS`).
      - The L8 findings are applied: CUSUM h = 15; ratio learning only in warm-up and
        lock; the TCXO weighted as untrained.
      - The Cortex-M33 image: flash 80.2 KiB of 256, RAM 70.4 KiB of 128. The linker
        script fails over budget; no static constructors and no heap (footprint check).
      - `gate rp2350-gpsdo-hat` passed. `tools/check.py gate` now gates rp2350
        platforms on qemu-cortex-m instead of kvm-x86_64.
- [ ] F4. Its simulated twin: the same composition built against the simulator and the
      L8 clock model, in ctest with fixed seeds and faults (GNSS outage, a jump in the
      receiver's time, a converter fault, an OCXO step), as every composition has.
      **Partial:**
      - The adversarial review has not run.
      - The ratio-learning gate is untested: its mutation survives, because the twin's
        DAC gain error is too small to show the leak.
      - The Pi clock is not modelled.

      Results from the 9 twin cases, each with its own fixed seed (merge 0b5cf766):
      - lock in 3310 s (bound 3467 s);
      - 4 h locked at 1.13 ns rms (bound 5.9 ns), the ensemble inside 3σ for 99.9 %;
      - a 2 h outage drifts 47.6 ns (3σ 408 ns), with the alarm and holdover shown;
      - a 300 ns receiver jump settles 3.5 ns from the new time;
      - a stuck converter: 600 PPS refused, 2.1 ns drift;
      - an OCXO step: 21.6 ns worst (bound 103 ns);
      - a cut DAC write is rewritten the next second.
      Mutations: five fail a twin case; one survives (above).
- [ ] F5. The same image on QEMU: the board-independent part of the composition on
      `qemu-cortex-m` (the constrained profile's preset), the chip's peripherals
      replaced by their register models.

### Updating the firmware (the owner's direction, 2026-12-12)
Both programmable parts are updated from the Pi, with no other tools or cables. A USB-C
port on the HAT also flashes the RP2350 from any computer, with the HAT on a Pi or not
(the owner's direction, 2026-12-12; decision D12).

The RP2350 has three paths (decisions D10 and D12):
- **Normal update, in band.** The Pi sends a new image over the host channel; the
  firmware writes it to the inactive slot of an A/B pair in flash and reboots into it
  on trial. The image confirms itself only after its self-test (clocks running, the
  converter answering, the loop entered); otherwise the next reset returns to the old
  slot.
- **Recovery, out of band.** The Pi's GPIO drives the RP2350's debug port (SWD: clock,
  data) and its reset line, so a Pi can load and flash any image, even over a firmware
  that no longer boots or answers.
- **USB-C, independent of the Pi.** The RP2350's boot ROM, entered with a BOOTSEL
  button, offers USB mass storage (copy a UF2 file) and its PICOBOOT protocol. This
  works on a bare HAT and on a bricked one, and needs no vtr USB code: vtr has no USB
  device stack (phase 13b plans host controllers only).

The LC99T is flashable: its hardware guide says firmware is upgraded over its one UART,
entered by holding BOOT high for about 50 ms at reset (RESET_N, active low, at least
100 ms). The protocol is in Quectel's "LG69T & LC29T & LC99T Firmware Upgrade Guide".
The RP2350 drives RESET_N and BOOT and owns the receiver's UART (decision D11).
- [x] U1. RP2350 research, recorded in the hardware profile: the boot ROM's partition
      table, A/B slots and trial boot; image signing and whether v1 uses it; the debug
      port's electrical needs (levels, series resistors, reset); what the Pi 3B, 4B
      and 5 need to drive it (an SWD driver over GPIO in OpenOCD or another tool).
      `f1-rp2350.md`: A/B partitions with try-before-you-buy (confirm within 16.7 s);
      OpenOCD `bcm2835gpio` (3B, 4B) and `linuxgpiod` (5); signing not used in v1.
- [ ] U2. LC99T upgrade protocol from Quectel's guide: framing, baud rates, how a failed
      upgrade is recovered, whether the module keeps its settings (survey position,
      PPS configuration) and what must be written back. The firmware files are
      Quectel's: they are fetched by the owner, not committed. partial: the Firmware
      Upgrade Guide (V1.6) needs a Quectel account, and Quectel's tools (QGNSS,
      GNSSFlashTool) are Windows programs. Entry (BOOT high about 50 ms from power-up)
      and the risk that settings are erased are known (`r1-lc99t.md`). The board
      therefore offers a transparent path (decision D11, revised), which any tool can
      use.
- [ ] U3. Board: the debug port and reset routed to header GPIOs with a jumper or
      switch to free them; the LC99T's RESET_N (open-drain driver, as the guide
      recommends) and BOOT on RP2350 pins; test pads on the receiver's UART, its BOOT
      and RESET_N for recovery by hand; the HAT ID EEPROM's write-protect jumper.
- [ ] U4. Firmware: the A/B update, trial boot and self-test confirmation in
      `platforms/rp2350-gpsdo-hat`; an image header (version, length, hash) checked
      before the switch. Tested in the simulated twin and on register models: power
      lost at every step of a write, a corrupt image, a self-test failure.
- [ ] U5. Firmware: a GNSS update mode. The GPSDO enters holdover, the RP2350 resets
      the LC99T into download mode and switches the receiver's UART to the Pi's pins
      (D11), then restores the receiver's configuration and leaves holdover once the
      receiver is healthy again. The upgrade protocol runs on the Pi (or on a PC
      reaching the Pi's serial port).
- [ ] U6. The Pi's tool: one command for each path (update the RP2350, recover the
      RP2350 over SWD, update the LC99T), built as a hosted vtr program; it refuses an
      image for the wrong board or receiver and reports what it did.
- [x] U7. USB-C research, recorded in the hardware profile: the boot ROM's UF2 and
      PICOBOOT behaviour with the A/B partition table (which slot a copied UF2 lands
      in, the family ID), the RP2350's USB pins and series resistors, the CC
      resistors for a sink, and reading the source's current advertisement from CC.
      `f1`, `r5`: a copied UF2 lands in the slot that is not preferred; 27 ohm series
      resistors; CC read by the ADC (1.5 A shows as 0.70 to 1.16 V). The boot ROM
      needs 12 MHz on XIN for USB, hence the XIN mux (0086).
- [ ] U8. Board: the USB-C receptacle (USB 2.0 only) on the outline's edge, ESD
      protection on D+/D-, 5.1 kohm CC pull-downs, the BOOTSEL button; the power path
      of D12 (an ideal-diode or load-switch mux so USB never back-feeds the Pi's 5 V
      and the Pi never drives the USB connector; the Raspberry Pi HAT specification's
      back-powering rule checked). Placement is part of R9.
- [ ] U9. Build output: the image as a UF2 file as well as the A/B slot image, for
      flashing from any computer with no tool. A vtr USB device stack (a serial port
      for the host protocol over USB) is not in v1; it would be its own item.

## Decisions
Decided on the branch (the owner's standing delegation for ad-hoc work). The
architecture is decision record 0086 (proposed); the items below are the smaller
choices.
- D1. The Pi 5 gets the RP1-clock measurement and the interrupt fallback, not a
  different mechanism for the system clock. R2 found that RP1's crystal also clocks the
  Pi 5's Ethernet PTP clock, so on the Pi 5 GPCLK0 measures the PTP hardware clock
  exactly; the system counter is reached through the marker (protocol design).
- D2. The external PPS and 10 MHz inputs keep their measurement channels (shared with
  the marker and the OCXO PPS read-back through a 2:1 multiplexer) and get unpopulated
  U.FL footprints in v1: the two board edges that can hold connectors are full with five
  SMAs and USB-C (`b5-fab.md`).
- D3. A plain OCXO PPS is added to the outputs: the divider exists anyway, and the
  frequency tier then has a PPS of its own.
- D4. The outputs are named GNSS, OCXO and ensemble. "Raw" and "disciplined" are not
  used, since both the OCXO and the ensemble are disciplined.
- D5. The LC99T's `CLK_OUT` is routed to a measurement channel.
- D6. The board is drawn in KiCad. Its schematic and board files are text, so they are
  reviewed and versioned like code, and its command-line tool runs the rule checks and
  exports without a display. The distribution's package is KiCad 7; a current release
  goes in the user directory (B1).
- D7. Board projects live in a new top-level directory, `hardware/<board>/`.
  `design/hardware/` keeps the profiles (the documents); `hardware/` holds what a
  manufacturer needs. Generated outputs are not committed.
- D8. The firmware runs on the RP2350's Cortex-M33 cores, not the Hazard3 cores. The
  estimators work in double precision (decision 0032); the Arm cores have a
  single-precision FPU and the chip's double-precision coprocessor, the Hazard3 cores
  have no FPU at all. Both are vtr targets, so this is a choice of build, checked in F1;
  the Hazard3 build stays a fallback. F1 found that compilers do not emit DCP code:
  doubles are software (libgcc) in v1, enough at 1 Hz; DCP helpers are an optimization
  for later. The boot ROM boots Arm images by default (`f1-rp2350.md`).
- D9. One core runs the firmware (the single-core rule). The second core stays free:
  using it for measurement is a multicore question for later, not a v1 need.
- D10. The RP2350 is updated in band (A/B slots with trial boot) and recovered out of
  band (SWD from the Pi's GPIO). The in-band path alone leaves a board that cannot be
  recovered once its firmware stops answering; SWD alone needs the Pi's pins and a
  debugger every time. The cost is three header pins.
- D11. The LC99T's UART ends at the RP2350 in normal operation. The RP2350 forwards its
  NMEA (with its own sentences added), so the GPSDO knows when the receiver goes away
  and enters holdover first. Revised after R1: the upgrade protocol is not public and
  Quectel's tools are Windows programs, so the update path is an analog switch
  (TS5A23157) the RP2350 controls, which connects the receiver's UART to the Pi's UART
  pins. Any tool at any baud rate then works, from the Pi or from a PC that reaches the
  Pi's serial port. Test pads keep a direct path for recovery by hand.
- D13. Research notes are kept in the repository (`design/hardware/gpsdo-hat-research/`)
  with a source for every fact, because the BOM and the review cite them.
- D12. USB-C is for flashing in v1, through the RP2350's boot ROM. USB power runs the
  digital domain (RP2350, flash, EEPROM, LC99T) through a power mux that cannot
  back-feed the Pi. The OCXO rail (up to about 3 W at start) is enabled only when its
  source can carry it: the Pi's 5 V, or a USB-C source advertising 1.5 A or more on CC.
  So a bare HAT on a capable USB-C supply also runs as a standalone GPSDO on the
  bench, and one on a weak port still flashes. A USB serial port in the firmware would
  need a vtr USB device stack, which is left for later (U9).
- D14. Low parts go on the underside (revised at layout, 2026-12-12). R2 had found
  that nothing fits under the HAT above a Pi 5's cooler. At layout, though, the top
  could not hold the board: about 1,460 mm² is free beside the OCXO, the receiver, the
  header and the connectors, against about 1,900 mm² of parts. Parts up to 0603 (at
  most 0.9 mm), small low ICs and test pads therefore go underneath when the top has
  no room within 3 mm of their pins. The 16 mm spacers leave about 2 mm over the
  cooler. The RF chain, the boost converter and its inductor stay on top.
  `untested`: the clearance must be measured on a Pi 5 with its cooler (B7).
- D15. The generated KiCad project (the schematic sheets, the symbols, the footprints,
  the `.kicad_pro`) is committed, as a reading of D7. Those files are what a reviewer
  or the owner opens. They are regenerated by `build.py sch` and checked by ERC and the
  netlist comparison. D7's "generated outputs" are the build products (Gerbers, renders,
  reports, the DSN and SES) and stay out. The routed `.kicad_pcb` is committed once
  it passes DRC.
- D16. Six layers (JLC06161H-1080), and the schematic reduced from 478 parts to 402. At
  478 parts the 4-layer board did not route, and the owner accepted more layers or
  fewer parts (2026-12-12); both were done. The routing stall later turned out to be
  the missing net classes in the DSN as well (see Resume here). Six layers stay for
  the ground planes under both component sides.

## Changes to shared rules
- A new top-level directory, `hardware/` (D7). `CLAUDE.md` and `README.md` gain a line
  for it when its first file lands (B1).

## Open questions
1. Quectel's LC99T Firmware Upgrade Guide (V1.6) and Protocol Specification (V1.2) need
   a Quectel account (or a request to support@quectel.com). With them, U2 and the Pi
   tool's receiver update (U6) can be written; without them the receiver is updated
   with Quectel's Windows tool through the transparent switch. The branch carries on
   either way.

## Log
- 2026-12-12: The request and a design conversation. Settled the three tiers, the
  measurement core, the Pi models, the size and the TCXO (see Request). Read the LC99T
  hardware design guide and the OSC5A2B02 datasheet scan; found that the Pi 5's RP1 has
  its own crystal. Not found: the LC99T's quantization error (R1); an original CTI
  datasheet (the scan is a reseller's copy). Branch and plan document created.
- 2026-12-12: The owner answered the open question (who draws the board): "the agent
  will need to find the correct BOM and then draw the PCB". Scope widened to the bill
  of materials, schematic and layout (items B1 to B8); KiCad chosen (D6; not installed
  on the development machine, the distribution offers 7.0.11) and `hardware/` added
  (D7). Ordering a board stays with the owner.
- 2026-12-12: The owner: the RP2350 runs vtr. Items F1 to F5 replace L9 (the HAL, the
  composition root, its simulated twin, the QEMU build); the Arm cores chosen for their
  double-precision coprocessor (D8), one core used (D9). Phase 15's RP2350 item is the
  roadmap overlap.
- 2026-12-12: The owner: the HAT updates its GNSS and flashes its RP2350. The LC99T is
  flashable over its UART (BOOT high at reset; Quectel's firmware upgrade guide, not
  yet read). Items U1 to U6; the RP2350 updated in band and recovered over SWD (D10),
  the receiver's UART owned by the RP2350 (D11).
- 2026-12-12: The owner: a USB-C port flashes the HAT without a Pi. Items U7 to U9;
  flashing through the boot ROM, the OCXO powered from USB only when the source
  advertises enough current, no back-feeding of the Pi (D12).
- 2026-12-12: The owner set the goal "execute the GPSDO HAT plan". Six research agents
  covered R1 to R8, F1, U1, U2 and U7. Their notes, with sources, are in
  `design/hardware/gpsdo-hat-research/`. Found:
  - The RP2350's boot ROM needs 12 MHz on XIN for USB boot, and the OCXO is off on a
    weak USB port, so a TCXO-or-OCXO mux feeds XIN and the TCXO is 12 MHz.
  - The RP2350's PIO resolves 13.3 ns, so two AS6500 TDCs carry the sub-ns.
  - The Si5340 locked to the OCXO realizes both ensemble outputs, and no delay line is
    needed.
  - The HAT+ standby state (5 V on, 3.3 V off) requires Ioff translators on every Pi
    line.
  - Nothing can go on the HAT's underside with the Pi 5's cooler.
  - The receiver's upgrade protocol is not public (D11 revised).

  The hardware profile, decision 0086 and the host protocol were written. KiCad 10.0.9
  was installed as a user Flatpak (B1, its README still to come). Sub-branches
  `ghat-nmea` (L1), `ghat-ensemble` (L4) and `ghat-efc` (L5) are in progress.
- 2026-12-12: The board generator (`hardware/gpsdo-hat/`):
  - The schematic and board are written from Python.
  - ERC, the netlist comparison, DRC with schematic parity, Freerouting and the
    renders are run by `build.py`.
  - Decision 0087 records the tools.
  - Freerouting's analytics were found on by default and turned off.

  B1 done. Four sub-branches draw the sheets: `ghat-sch-power` (power and Pi header),
  `ghat-sch-clock` (OCXO, control voltage, synthesizer and outputs), `ghat-sch-gnss`
  (receiver and measurement) and `ghat-sch-mcu` (RP2350).
- 2026-12-12: The four sheets were merged, and so were the libraries, each partial
  until its review:
  - L1 `nmea`, L2 `hatproto`, L3 capture, L4 `clock_ensemble`, L5 two-DAC;
  - L7 `serial-bus` and the TI, ScioSense and Skyworks drivers;
  - L8 the HAT twin;
  - F2 `hal/rp2350`;
  - F3 and F4, the firmware and its twin.

  The board:
  - Placement went two-sided (D14).
  - The 4-layer route stalled, and the owner accepted more layers or fewer parts. Both
    were done (D16): six layers, and 478 parts down to 402.
  - The stall's real cause was found later: the DSN carried no net classes.
    9e2cca54 and d65b042e fix it, and the first route with them was cut short by the
    pause.
- 2026-12-12 23:15: Paused at the owner's request. Every agent and every build was
  stopped. "Resume here" at the top says where everything stands and what comes next.
- 2026-12-12: merged as 03e39a1a (tools/adhoc.py close).
