# 0086: The GPSDO HAT's architecture: three tiers, the measurement core, the control voltage and the boot clock

- Status: auto-accepted (decided on the ad-hoc branch `gpsdo-hat` under the owner's
  delegation, 2026-12-12; the tiers, the measurement core, the Pi models, the outline
  and the TCXO were the owner's choices that day)
- Date: 2026-12-12
- Phase: ad hoc (`plan/adhoc/gpsdo-hat.md`); overlaps phases 13 and 15
- Governs: `hal/sciosense/`, `hal/skyworks/`, `hardware/gpsdo-hat/`,
  `libraries/time/gpsdo/`

## Context
The owner wants a GPSDO HAT for the Raspberry Pi 3B, 4B and 5: a Quectel LC99T receiver,
a CTI OSC5A2B02 OCXO (salvage, about 1 ppm/V over 0 to 4 V), an onboard TCXO, an RP2350
running vtr, a strict HAT+ outline, and a clock that "combines all of those inputs into
something better than just picking the best clock", measured to sub-nanosecond
resolution. The hardware profile (`design/hardware/gpsdo-hat.md`) and its research
notes (`design/hardware/gpsdo-hat-research/`) hold the facts; this record holds the
choices with alternatives.

## Alternatives
1. **Where disciplining acts.**
   - A free-running OCXO, with every output synthesized. This gives up the OCXO's own
     phase noise on every output.
   - **The OCXO steered for frequency, with an ensemble time realized by a synthesizer
     (chosen; the owner's three tiers).**
   - The OCXO steered for both frequency and phase. Its output then carries the loop's
     compromise between GNSS noise and phase tracking.
2. **Measurement core.**
   - An FPGA carry-chain TDC. It scales to any channel count, but brings an HDL
     toolchain the repository does not have.
   - TDC7200s: cheap and in stock, but each needs arming, gating and a PIO coarse count;
     35 ps single shot, 55 ps LSB.
   - **Two AS6500s referenced to the OCXO (chosen).** Eight channels timestamp every
     edge at 20 ps rms. The cost is supply risk: none at LCSC, and a factory lead time
     of 52 weeks or more.
   - RP2350 PIO alone: 13.3 ns resolution, far from sub-ns.
3. **Clock-rate inputs** (10 to 54 MHz).
   - Divide to a low rate in PIO. The divider's jitter enters the measurement.
   - **An edge picker per input: a flip-flop clocked by the input, armed by the MCU
     (chosen).** It passes one true input edge to the TDC.
   - A digital dual-mixer front end: about 1 ps, but it needs an offset clock and
     counting logic. Left for later, on the synthesizer's spare output.
4. **Ensemble outputs.**
   - A DDS. Only 48-bit parts reach 1e-12 steps; the 28- and 32-bit parts are far too
     coarse.
   - A programmable delay line for the PPS. The parts span about 10 ns, need ECL
     levels, and cover only a tenth of a 10 MHz cycle.
   - TI LMK05318B: under 1e-12 steps, 3.3 V core only, EEPROM. But only one domain is
     steerable, and it draws about 1 W.
   - **Skyworks Si5340 locked to the OCXO (about 1 MHz loop bandwidth), stepping its
     output dividers; the ensemble PPS is a PIO pulse retimed by a flip-flop on the
     ensemble 10 MHz (chosen).** Both ensemble outputs share one phase, and any phase is
     reached by a timed frequency offset.
5. **Control voltage** (about 1 ppm/V, so 1 uV is 1e-12).
   - One 16-bit DAC over 4 V: 6e-11 per step.
   - One 20-bit DAC (AD5791): 4e-12 per step, expensive, and no better at the pin than
     two 16-bit DACs.
   - **A coarse and a fine DAC8830, summed 1:100, sharing a REF7040 so reference drift
     is common to both (chosen).** 6.2e-13 per fine step, about 6.6e-13 p-p noise at the
     pin.
6. **The RP2350's clock.** The boot ROM assumes 12 MHz on XIN for USB boot, and the OCXO
   is unpowered on a weak USB port.
   - The OCXO only, with OTP rows set for 10 MHz. USB boot then fails whenever the OCXO
     is off, which is exactly when USB flashing is needed.
   - Its own 12 MHz crystal. The MCU's timers would then never be in the OCXO's domain.
   - **A 74LVC1G157 mux on XIN: the 12 MHz TCXO at reset, the OCXO once warm (chosen).**
     USB boot needs no OTP and no OCXO, and warm-up runs in the TCXO's domain.
7. **Pi interface.**
   - Direct GPIO. This back-powers a Pi in the HAT+ standby state (5 V on, 3.3 V off).
   - **Dual-supply translators with Ioff, Pi side powered from the Pi's 3.3 V (chosen).**
8. **MCU package.**
   - RP2350A: 30 GPIOs, fewer than the board needs.
   - **RP2350B, 48 GPIOs (chosen),** with a W25Q128JV.
   - RP2354B, with flash in the package: a later option.

## Decision
The options marked chosen. The TCXO runs at 12 MHz: a SiT5356 MEMS Super-TCXO (ADEV
about 1.5e-11 at 10 s), because the XIN mux needs 12 MHz and 12 MHz is not a harmonic
of 10 MHz. The TDC fallback if the AS6500 cannot be bought is the TDC7200 with a PIO
coarse count.

## Consequences
- **Measurement and outputs.**
  - Every measurement is in OCXO time; the firmware converts the TDC's reference index
    and stop time to exact phase. The HAT's own outputs are read back on TDC channels,
    so output-path delays are measured, not assumed.
  - The ensemble 10 MHz carries the synthesizer's additive noise outside its loop
    bandwidth. Close in, it is the OCXO's.
- **Firmware.**
  - The firmware owns more sequencing: the XIN mux switch and PLL relock, the
    Si5340's register load at boot, and the edge pickers' arm line.
  - About 40 GPIOs and the larger QFN-80 package.
- **Board.**
  - It is crowded, with about 30 ICs on one side of a HAT.
  - Item R9 decides the fit. The OCXO PPS read-back and the U.FL footprints are the
    first to go.
- **Revisit** if the AS6500 stays unobtainable, if the Si5340's added noise shows at
  1 to 100 s **(bench)**, or if a Pi 5 GPCLK pin can take a clock in.

## Evidence
`design/hardware/gpsdo-hat-research/`: r3 (TDC, synthesizer, delay, buffers, TCXO), r5
(control voltage, power), f1 (RP2350 clocks and boot ROM, datasheet sections 5.2.8.1,
8.2.1 and 8.6), r2 (HAT+ standby state), b5 (outline and fabrication), r1 (receiver).
All gathered 2026-12-12. Analog Devices' site did not answer that day, so its figures
there are marked unverified.
