# Phase 13e: The GPSDO HAT, from the ad-hoc branch to a working board (M17)

From the owner's ad-hoc branch `gpsdo-hat` (paused and merged incomplete, 2026-12-12,
03e39a1a; plan document [`plan/adhoc/gpsdo-hat.md`](adhoc/gpsdo-hat.md), whose "Resume
here" section has the detail and the commands). Placed by Claude under the delegation,
2026-12-12. Item ids (R, D, B, L, F, U) are the branch's, so its log and commits still
read.

The HAT: a Raspberry Pi 3B, 4B or 5 HAT with a Quectel LC99T, a steered CTI OSC5A2B02
OCXO, a TCXO and an RP2350 running vtr with AS6500 time-to-digital converters. It has
three tiers of output (GNSS raw, steered OCXO, ensemble) and cross-timestamps to the
Pi's clock. Hardware profile: `design/hardware/gpsdo-hat.md`. Decisions 0086 (the
architecture) and 0087 (KiCad and Freerouting), both proposed.

What landed: the libraries `nmea`, `hatproto` and `serial-bus`, and extensions to
`gpsdo` (capture, the N-clock ensemble), `servo` (the two-DAC actuator) and `clocksim`
(the HAT twin). It also brought the drivers `hal/ti`, `hal/sciosense`, `hal/skyworks`
and `hal/rp2350`, the composition `platforms/rp2350-gpsdo-hat` with its twin, and the
generated KiCad project in `hardware/gpsdo-hat/` (schematic done; placement done;
routing not done).

This phase is M17, the GPSDO HAT (`plan/milestones.md`, "The milestones after M4"):
since 2026-12-17 it holds the HAT's board and firmware, the precision-time items of
phase 13 the HAT needs, and the HAT's bring-up on the bench, which moved from phase 15
(the last two sections). Only that last section needs a built board; sending
fabrication files out needs the owner's go-ahead. The gpsdo, servo and clocksim work
here also serves phase 13's protocols.

## Carried first

- [ ] Merge `ghat-outputs` (L6; last commit b95a21ac; worktree
      `~/.worktrees/vtr/ghat-outputs`). Gate `rp2350-gpsdo-hat`, `gpsdo` and `clocksim`
      first, one after another. Still partial after the merge:
      - the image uses `no_outputs`, with no Si5340 or PIO-placer board driver;
      - the twin's read-back channels are linear;
      - a stuck synthesizer faults repeatedly;
      - no benchmark.
- [ ] No HAT component has had its fresh-session adversarial review. Run it for each
      (L1 to L8, F2 to F4) before any is ticked, and fix or carry its findings.
- [x] Benchmarks on a quiet machine: `nmea_bench`, `hatproto_bench`, `serial_bus_bench`,
      `gpsdo_bench`, `servo_bench`, `clocksim_bench`, `ti_bench`, `sciosense_bench`,
      `skyworks_bench`, `rp2350_bench` and `gpsdo_hat_bench` under the lock at load 0.99
      to 1.14 (2026-12-16), in their READMEs.
  - [ ] `serial_bus_bench`, `ti_bench`, `rp2350_bench` and `sciosense_bench`'s
        single-channel read read 0.0 to 0.4 ns: over a bus that answers at once the
        compiler folds the call, so they measure nothing; give them a bus the compiler
        cannot see through (a `do_not_optimize` on its state) or drop them.
  - [ ] `servo_bench`'s EFC model learn + inverse reads 281.6 ns where the quiet run of
        2026-12-09 gave 127.2: find what changed.
- [x] gpsdo's default `cusum_h` is 15, and the firmware and its simulated loop use it: a
      good receiver is refused once in 190 simulated days, where 8 did it five times a day
      (decision 0032's amendment has the measurements and the cost).
  - [ ] A real receiver's errors are not independent, and then no threshold holds that
        rate: 1 ns that lasts some 100 s gives 66 to 82 refusals a day unless
        `bias_allowance` covers three times it. The firmware allows 50 ps, for the
        converter only. Measure the receiver's correlated error on the bench (phase 15)
        and set the allowance from it.
- [ ] A `linux-fuzz` campaign for `hatproto`; only its seeds have run.
- [x] The merged worktrees removed... (done: plan/done/phase-13e-gpsdo-hat.md)

## Research and design

- [ ] R9. Floorplan on the 65 x 56 mm outline: what fits, which connectors are SMA, the
      OCXO's height. It is written into the profile but not checked.
- [ ] D-4. The Pi side: a PTP hardware clock driver or a daemon feeding chrony. Decide
      first, from R2's findings.

## Bill of materials and board

- [ ] B2. The complete BOM: manufacturer part numbers, datasheets, reasons, second
      sources, availability, prices and the total. It says where salvage OCXO units come
      from and what incoming test accepts one. `build.py bom` lists 391 parts on 123
      lines; four lines aren't stocked by LCSC (the header, the REF7040, the LC99T and
      the OCXO).
- [ ] B3. Symbols and footprints the KiCad libraries lack (LC99T, OSC5A2B02, AS6500,
      Si5340), each checked against the datasheet's land pattern and pin table, with the
      check recorded.
- [ ] B4. The schematic: ERC clean (402 parts, 0 errors, 256 nets), every pin accounted
      for, and the RP2350 pin map matching the profile. To close: the pin-by-pin check.
- [ ] B5. Stackup and rules: six layers, JLC06161H-1080. The 0.13 mm RF50 width is
      computed. Confirm it in JLCPCB's calculator.
- [ ] B6. Layout. Placement fits all 406 footprints. Still to do:
      - routing (`build.py pcb --passes 40`, about 40 minutes or more, in the
        background), then `build.py drc` with 0 violations and 0 unconnected, then
        `build.py render`;
      - pours for VBUS and the TPS2121 output to the boost (up to 1.8 A);
      - stitching vias along the 50 ohm line.
- [ ] B7. The board review. The `adversarial-review` skill adapted to a board: a fresh
      session reads the schematic and layout against the datasheets. The owner looks at
      the renders. Also check the clearance over a measured Pi 5 cooler and the 50 ohm
      width.
- [ ] B8. Fabrication outputs (Gerbers, drill, positions, the manufacturer's BOM), made
      by one command.
- [ ] U3. On the board: SWD and reset reach header GPIOs, with a jumper to free them.
      The LC99T's RESET_N (open drain) and BOOT go to RP2350 pins. Test pads on the
      receiver's UART, BOOT and RESET_N. A write-protect jumper for the ID EEPROM.
- [ ] U8. On the board: the USB-C receptacle (USB 2.0) on the edge, with ESD protection,
      5.1 kohm CC pull-downs and the BOOTSEL button. The D12 power path must never
      back-feed the Pi's 5 V, per the HAT specification's back-powering rule.

## Libraries and firmware (the `new-library` gates and `plan/rules.md` apply)

Each of these landed and passed its gate. Each is partial until its adversarial review
and quiet-machine benchmark (above); the extra gaps are listed.
- [ ] L1. `nmea` (NMEA and PSTM). Gaps: no real peer until the bench; which pulse the
      quantization error belongs to, and its sign; `$PSTMPPSDATA` before a fix.
- [ ] L2. `hatproto` (the host protocol, D-3). Gaps: the fuzz campaign (above); the
      hazard of a false long-frame header holding real frames for up to 1036 bytes.
- [ ] L3. `gpsdo/capture.hpp`. Gaps: whether the AS6500 channels share one
      nonlinearity (a bench question), and the REFID width (configurable). A calibration
      table needs about a day of edges.
- [ ] L4. `clock_ensemble<N, G>` and `characterizer`. Gaps: flicker noise is not
      modelled; correlations must be declared, since nothing detects them.
- [ ] L5. `servo/two_dac.hpp`. Not supported: online tau, a drifting ratio, and outlier
      rejection of the ratio fits.
- [ ] L6. Ensemble outputs: merge first (above).
- [ ] L7. `serial-bus`, `hal/ti`, `hal/sciosense`, `hal/skyworks`, against register
      models. Gaps: the datasheet questions in each README (AS6500 CFG2, CFG7, CFG13,
      REFID width, tPOR; Si534x NUM width, FSTEPW sign, Rev D postamble). No real
      ClockBuilder register list has been tried. AS6500 overruns are inferred.
- [ ] L8. `clocksim/hat.hpp`. Not modelled: the XIN mux and the TCXO in warm-up, the
      ensemble outputs and Pi inputs, supply sensitivity, CLK_OUT in an outage, FIFO
      and SPI timing. The qErr convention is an assumption.
- [ ] F2. `hal/rp2350` (clocks, timer, GPIO, PIO, SPI, I2C, UART, DMA) against register
      models. Hazards in its README: edge-capture counts wrap every 57 s; erratum E9 on
      inputs with pull-downs. It has never run on the chip.
- [ ] F3. `platforms/rp2350-gpsdo-hat`. The image uses 80 of 256 KiB of flash and 70 of
      128 KiB of RAM. Not composed yet:
      - the cross-timestamp messages and the marker input;
      - the host commands (`$PVTRC`, `config`);
      - the USB supply check before the OCXO starts (needs an RP2350 ADC driver);
      - a watchdog (a panic halts).
- [ ] F4. The firmware twin (9 cases). Gaps: the ratio-learning rule's mutation
      survives, because the twin's DAC gain error is too small to show it; the Pi clock
      is not modelled.
- [ ] F5. The image on QEMU: the board-independent part on `qemu-cortex-m`, with the
      peripherals replaced by register models.

## Updating the firmware

- [ ] U2. The LC99T upgrade protocol. Quectel's guide (V1.6) needs an account, and its
      tools are Windows programs. The board offers a transparent UART path instead
      (D11). Open: framing, recovery after a failed upgrade, and which settings must be
      written back. The owner fetches the guide and the firmware files; neither is
      committed.
- [ ] U4. A/B update with trial boot and self-test confirmation, and an image header
      checked before the switch. Tested in the twin and on register models: power lost
      at every step, a corrupt image, a failed self-test.
- [ ] U5. GNSS update mode: holdover, the receiver into download mode, its UART switched
      to the Pi, then its configuration restored.
- [ ] U6. The Pi's tool: one hosted vtr command per path (update the RP2350, recover it
      over SWD, update the LC99T). It refuses an image for the wrong board.
- [ ] U9. A UF2 file beside the A/B slot image. A vtr USB device stack is not in v1.

## The precision time the HAT needs (from phase 13)

Moved from phase 13 on 2026-12-17, when the phases were aligned with the milestones:
M17 is the HAT "with phase 13's precision time before it", and these are the items of
phase 13 the HAT and its Pi side use (PPS, GNSS, the disciplining twin, the stability
statistics). Phase 13 keeps the network time protocols (M18).

- From phase 13 (2026-12-17):
  - [ ] PPS input: capture of pulse edges with their timestamps (RFC 2783 semantics), pulse
        validation, and association with a coarse time source (GNSS or NTP) to number them.
  - [ ] GNSS receiver protocols: NMEA 0183 sentences (RMC, GGA, ZDA, GSA) and u-blox UBX
        (NAV-PVT, TIM-TP, TIM-TM2, configuration), parsers fuzzed, as time and PPS-numbering
        sources.
    - Overlap (the cohesion review, 2026-12-17): L1 above, `nmea`, already parses RMC,
      GGA, ZDA and GSA (its README, "Standard sentences"), fuzzed, so this item's NMEA
      half is L1's work; what is left here is UBX, for u-blox receivers, which the HAT
      does not carry (whether UBX stays in M17 or goes to M18 is a question for the
      owner).
  - [ ] Simulated twin: oscillators with configurable noise (white and flicker phase and
        frequency, random walk), PPS with jitter and dropouts, network delay asymmetry; tests
        assert lock, holdover and source selection with fixed seeds.
- From phase 13, Carried from phase 8 (Claude, under the 2026-12-09 delegation):
  - [ ] TheoBR has no EDF.
  - [ ] Theo1 for PM noise past m = 512.
  - [ ] A full `gate gpsdo`, `gate servo` and `gate estimation` rerun after the last
        commits.

## Bring-up on the bench (from phase 15)

Moved from phase 15 on 2026-12-17, one phase per hardware target: the HAT's own
bring-up. It follows phase 15's method (its introduction), and needs the owner's
go-ahead to send the files out and a Raspberry Pi to host the board (the Pi phases come
first, M13 to M16). The bench questions moved to phase 15's GPSDO HAT item on
2026-12-14 and came back with it.

- From phase 15, Microcontrollers:
  - [ ] The GPSDO HAT (phase 13e): order the board (sending the files needs the owner's
        go-ahead), populate it, and bring up its firmware. Answer the datasheet questions
        in its components' READMEs: AS6500, Si534x, the PIO timing, the LC99T's qErr sign
        and pulse, and the salvage OCXO's output and control range. Measure its stability
        against the twin's predictions.
        - From 13e's "For phase 15 (the bench)" (moved 2026-12-14): The datasheet
          questions in each component's README (AS6500, Si534x, the RP2350's PIO
          timing, the LC99T's qErr sign and pulse) stay open until the bench or the
          vendors answer. So do the OCXO's output type and control range on real
          salvage units.
- From phase 15, Precision time:
  - [ ] Precision time on real boards (phases 13 and 13k item 6):
        - PPS from a GNSS receiver over GPIO, and NIC timestamps;
        - real oscillators (crystal, TCXO, OCXO) measured and disciplined;
        - NMEA and UBX from a real receiver.
