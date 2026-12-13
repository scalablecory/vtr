# Hardware profile: the GPSDO HAT for the Raspberry Pi

Status: profile for ad-hoc branch `gpsdo-hat` (`plan/adhoc/gpsdo-hat.md`), item D-1.
Decided on the branch under the owner's delegation (2026-12-12); the architecture's
decision record is 0064 (proposed). No board is built before phase 15: every figure
below that only a board can confirm is marked **(bench)**.

The research behind it, with a source for every fact, is in
`design/hardware/gpsdo-hat-research/`:
- [r1-lc99t](gpsdo-hat-research/r1-lc99t.md): the receiver's protocol and hardware.
- [r2-pi](gpsdo-hat-research/r2-pi.md): the Pi's clocks, the HAT+ specification and
  the header pins.
- [r3-timing-silicon](gpsdo-hat-research/r3-timing-silicon.md): the TDC, synthesizer,
  delay, buffers and TCXO.
- [r5-analog-power](gpsdo-hat-research/r5-analog-power.md): the control voltage,
  power, USB-C and antenna supply.
- [f1-rp2350](gpsdo-hat-research/f1-rp2350.md): the MCU's clocks, timestamping, boot and
  update.
- [b5-fab](gpsdo-hat-research/b5-fab.md): fabrication, the HAT outline, connectors and
  layout.

The host protocol is `gpsdo-hat-protocol.md`. The standalone GPSDO (`gpsdo.md`,
decision 0032) is the other hardware profile; the algorithms are shared.

## What it is
A Raspberry Pi HAT (Pi 3B, 4B, 5; HAT+ outline, 65 x 56 mm) with:
- **Three tiers of output.**
  - GNSS: the receiver's PPS, untouched.
  - OCXO: the OCXO's 10 MHz and its PPS, steered gently for frequency.
  - Ensemble: a PPS and a 10 MHz carrying the ensemble time.
- **Inputs measured against the OCXO.** These are the GNSS PPS, the receiver's 10 MHz,
  an onboard TCXO, the Pi's clock and the HAT's own outputs read back. The external
  PPS and 10 MHz inputs have unpopulated U.FL footprints in v1.
- **Links to the Pi.**
  - NMEA plus the HAT's sentences on the UART.
  - Binary frames on SPI.
  - PPS lines and the cross-timestamps.
- **Updates.**
  - The RP2350, from the Pi in band, from the Pi over SWD, or over USB-C with no Pi.
  - The receiver, through a transparent UART switch.

## Block diagram and clock tree
```
 antenna SMA --ESD--bias-T--SAW--> LC99T (L1+L5) --1PPS---------+--> PPS buf --> SMA, header
            ^                       |  UART  | CLK_OUT 10 MHz    |                (via Pi-side
            | TPS2553 (limit, det.) |        +--> edge picker ---)--> TDC1.ch3     translator)
                                    v                            +--> TDC1.ch1, RP2350 GPIO
                       UART switch (RP2350 UART1 | Pi UART)

 OCXO OSC5A2B02 --5 V CMOS--> LVC1G125 (3.3 V) --> LMK1C1106 fan-out:
   ^ EFC                          1: XIN mux (OCXO | TCXO 12 MHz) --> RP2350B XIN -> PLLs
   |                              2: TDC1 REFCLK     3: TDC2 REFCLK     4: Si5340 IN0
 DAC8830 coarse --+               5: OCXO 10 MHz SMA driver + LPF       6: header 10 MHz gate
 DAC8830 fine ----+-- sum, RC --> EFC      (OCXO PPS: PIO pulse retimed by a 74LVC1G74 on
   REF7040 4.096 V (both DACs)              the OCXO clock --> header, TDC2.ch4)

 Si5340 (DCO steps, phase-continuous) OUT0 ens 10 MHz --> SMA driver + LPF, header gate
                                      OUT1 ens 10 MHz --> 74LVC1G74 retimes PIO PPS --> ens PPS
                                      OUT2 ens 10 MHz --> edge picker --> TDC2 (read-back)
                                      OUT3 spare (DMTD offset clock, later)
 ens PPS --> SMA driver, header, TDC1.ch2 (read-back)
 TCXO 12 MHz --> XIN mux, edge picker --> TDC1.ch4
 Pi GPCLK0 --> edge picker --> TDC2.ch1           Pi marker --> TDC2.ch3
 TDC1, TDC2 (AS6500, SPI) ---+
 DACs, Si5340, TMP117 x3 ----+--> RP2350B (Cortex-M33, vtr) --> SPI slave, UART to the Pi
```

### Why this clock tree
- **The OCXO is the reference of every measurement.** Both TDCs take the OCXO's 10 MHz
  as their reference clock, and the RP2350 runs from it after warm-up. A timestamp is
  therefore "input edge minus OCXO time", exactly as in decision 0032.
- **The XIN mux (decision 0064).** The RP2350's boot ROM assumes 12 MHz on XIN
  for USB boot. On a weak USB port the OCXO is unpowered, so it cannot be the boot
  clock.
  - At reset, a 74LVC1G157 selects the 12 MHz TCXO. USB flashing then works with no
    OTP setting and no OCXO.
  - The firmware moves the system clock to the ring oscillator, switches the mux to the
    OCXO once it is warm, and relocks the PLLs. From 10 MHz: system clock
    10 x 150 / 5 / 2 = 150 MHz, USB 10 x 144 / 6 / 5 = 48 MHz.
  - While the OCXO warms up, the firmware runs in the TCXO's domain, as decision 0032's
    warm-up mode intends.
- **Ensemble outputs from one synthesizer.** The Si5340 locks to the OCXO with a loop
  bandwidth of about 1 MHz, so its close-in noise is the OCXO's. Its output dividers
  step frequency in increments of about 1e-12, and a timed frequency offset moves the
  phase by any amount, continuously.
  - The ensemble PPS is a PIO pulse retimed by a flip-flop on the ensemble 10 MHz, so
    the two ensemble outputs share one phase.
  - No delay-line chip is needed. The delay lines considered (MC100EP195B, SY89295U,
    NB6L295) span only about 10 ns and need ECL levels; the flip-flop plus synthesizer
    phase covers a full cycle.
- **AS6500 TDCs.** Each part timestamps every edge on 4 channels against its reference
  clock: 20 ps rms single-shot (10 ps in the 4x mode), INL 20 ps max, read over SPI.
  - The rejected alternative was eight TDC7200s, each needing arming, gating and a PIO
    coarse count, at 35 ps.
  - Clock-rate inputs (10 to 54 MHz) reach a TDC through an **edge picker**: a
    74LVC1G74 clocked by the input, with D high and CLR driven by an arm line. It passes
    the first input edge after arming, and the RP2350 arms all pickers together a few
    hundred times a second.
- **The TCXO is 12 MHz.** The XIN mux needs that frequency, and 12 MHz is not a
  harmonic of 10 MHz. The part is a SiTime SiT5356 (MEMS Super-TCXO): ADEV about
  1.5e-11 at 10 s, close to the OCXO's specification.

## Measurement channels
| TDC | Channel | Input | Path |
|---|---|---|---|
| 1 | 1 | GNSS PPS | SN74LVC1G17 Schmitt buffer on +3V3_CLK. The receiver's high level is guaranteed only to VCC - 0.4 V of its own rail, and the TDC needs VDD - 0.4 V of +3V3_CLK. The buffer's fixed delay is calibrated with the cable delay. |
| 1 | 2 | Ensemble PPS (read-back) | direct, from the output driver's input |
| 1 | 3 | Receiver 10 MHz (CLK_OUT) | edge picker |
| 1 | 4 | TCXO 12 MHz | edge picker |
| 2 | 1 | Pi GPCLK0 | edge picker (via the Pi-side translator) |
| 2 | 2 | Ensemble 10 MHz (read-back) | edge picker |
| 2 | 3 | Pi marker | direct (via the translator) |
| 2 | 4 | OCXO PPS (read-back) | direct |

The external PPS and 10 MHz inputs (decision D2) would share channels 2.3 and 2.4 with
the marker and the OCXO PPS read-back through a 2:1 multiplexer. In v1 they are U.FL
footprints routed to the multiplexer's unpopulated pads.

## Outputs
| Output | Connector | Driver |
|---|---|---|
| GNSS PPS | SMA (left edge) | SN74LVC8T245 (3.3 V to 5 V), four bits paralleled through a 4 x 180 ohm array: about 48 ohm source, about 2.5 V into 50 ohm, 5 V into a high impedance |
| Ensemble PPS | SMA (bottom edge) | as above |
| OCXO 10 MHz | SMA (bottom edge) | 74LVC125A quad, four gates paralleled through a 4 x 180 ohm array (48 ohm typical source) into a 7th-order 50 ohm low-pass, -3 dB at 13.5 MHz: about +10 dBm sine, 3rd harmonic -54 dBc |
| Ensemble 10 MHz | SMA (bottom edge) | as above |
| GNSS, OCXO and ensemble PPS; OCXO and ensemble 10 MHz | header (GPIO 18, 27, 23, 5, 6) | Pi-side translator; the 10 MHz lines gated by LMK1C1102 enables, off by default |
| NMEA and binary | header (UART, SPI) | Pi-side translator |

## Interfaces to the Pi
The pins are in `gpsdo-hat-protocol.md`, "Header pins".
- **Pi-side translators.** Every line between the HAT and the Pi goes through a
  dual-supply translator: two SN74AXC8T245 (one per direction) and a TXS0101 for SWDIO. The Pi side is powered from the Pi's 3.3 V and the HAT side from the HAT's own
  3.3 V. The HAT+ standby state has the Pi's 5 V on and its 3.3 V off. The HAT stays
  powered from 5 V, so it must not drive a Pi pin then, and the translators' Ioff and
  their Pi-side supply ensure it does not.
- **SWDIO** changes direction within a transaction, and nothing on the HAT knows when,
  so a direction-pin translator cannot carry it. It goes through a TXS0101
  auto-direction translator (Ioff on both sides) with 1 kohm in series; SWCLK goes
  through the Pi-to-HAT SN74AXC8T245. The turnaround at OpenOCD's 360 to 800 kHz is
  **(bench)**.
- **RUN** (Pi GPIO 26): an open-drain NMOS on the HAT side, gate driven from the Pi
  side through the translator, so an unpowered Pi cannot hold the RP2350 in reset.
- **ID EEPROM:** a CAT24C32 at 0x50 on GPIO 0/1 with 3.9 kohm pull-ups, write-protected
  by default (a jumper pad removes the protection).

## The receiver
- **Supply.** The LC99T gets its own LDO (TLV75733P, enable from the RP2350), so the
  firmware can power-cycle a hung receiver. V_BCKP comes from the always-on 3.3 V
  through a Schottky diode, so it is up before VCC and stays up across a power cycle
  for hot starts. It draws 55 uA in backup and 280 uA running.
- **Control lines.**
  - RESET_N: an open-drain 2N7002 driven by the RP2350, low for at least 100 ms. No
    external pull-up; the module pulls it up internally to V_BCKP.
  - BOOT: the module drives this pin itself in normal operation. The RP2350 reaches it
    only through 1 kohm, and drives it high only to enter download mode.
- **UART.** A TS5A23157 dual SPDT switch connects the module's UART to the RP2350's
  UART1 (the default, with a pull-down on the select line) or to the Pi's UART pins.
  The second path is the transparent update path; Quectel's upgrade protocol is not
  public (open item U2).
- **RF.** SMA, then an ESD diode of at most 0.6 pF, then the bias-T (choke at least
  68 nH per Quectel, high self-resonance; 100 pF DC block), then the SAW filter
  (RF360 B39162B2651P810, as Quectel suggests), then RF_IN. The trace is grounded
  coplanar waveguide, under 10 mm.
- **Antenna supply.** 3.3 V through a TPS2553 current limit set to about 130 mA. Its
  FAULT output goes to a GPIO, and a 10 ohm shunt read by two ADC inputs detects an open
  or shorted antenna.
- **Heat.** The module draws about 1 W, and Quectel requires a heatsink, so a stick-on
  heatsink goes on its shield. The Pi 5's Active Cooler blows upward through the gap
  between the boards **(bench)**.

## The OCXO and its control voltage
- **Supply.** A TPS61089 boost to 6.0 V (forced PWM, soft start), then an LC filter,
  then a TPS7A47 LDO set to 5.00 V. It is enabled only when its source can carry the
  OCXO's start current (decision D12).
  - The OCXO moves about 8e-12 per mV of supply, so the LDO's regulation matters more
    than its noise.
  - Fallback: a TPS61178 boost synchronized to a divided OCXO clock, if the switching
    harmonics show up as a spur **(bench)**.
- **Control voltage.** Two DAC8830s (16-bit, unbuffered, 0.1 ppm/C gain drift) share a
  REF7040 4.096 V reference, so reference drift is common to both paths.
  - The coarse DAC drives the full 0 to 4.096 V through an OPA2387 buffer: 6.2e-11 per
    step.
  - The fine DAC is summed through 1 kohm / 100 kohm to about +/- 20 mV at the pin
    (+/- 20 ppb): 6.2e-13 per step before dither.
  - A 47 kohm / 2.2 uF (C0G) low-pass (tau about 0.1 s) sits at the EFC pin, inside a
    guard ring, with its ground returned at the OCXO's ground pin.
  - Noise budget: about 0.66 uV p-p (0.1 to 10 Hz) at the pin, about 6.6e-13 p-p.
    Reference tempco about 4.4e-12 per C at 2.2 V.
- **The two-DAC actuator** is in `servo` (item L5). It recentres the coarse DAC through
  the fine one without a frequency step.
- **Temperature.** Three TMP117 sensors: at the OCXO (0x48), the TCXO (0x49) and the
  reference and DACs (0x4A).

## The RP2350
- **Part.** RP2350B (QFN-80, 48 GPIO, 8 ADC inputs on GPIO 40 to 47) with a W25Q128JV
  QSPI flash.
  - The HAT needs about 40 GPIOs: two UARTs, SPI slave and master, I2C, the attention
    line, PPS pulses, arm, gates, receiver control, power enables, the XIN mux select,
    Pi-3.3 V sense and LEDs; plus the ADC for CC1/CC2, antenna current and the OCXO rail.
  - The RP2350A's 30 GPIOs are not enough.
  - Pin assignment is part of the schematic (item B4), checked against the datasheet's
    function table.
- **Core regulator.** Built as in "Hardware design with RP2350": a 3.3 uH Abracon
  AOTA-B201610S3R3-101-T (polarity-marked), 4.7 uF in and out, and 33 ohm + 4.7 uF on
  VREG_AVDD.
- **Timestamps.** Sub-nanosecond timing comes from the TDCs. The RP2350 contributes the
  coarse second, through the GNSS PPS on a GPIO, and PIO pulses (2 system clocks,
  13.3 ns). The 64-bit TIMER counts system clocks as the epoch.
- **Doubles.** The Cortex-M33 FPU is single precision; doubles are software (or the
  DCP coprocessor, 6 to 51 cycles per operation, which compilers do not emit). At 1 Hz
  either is enough (decision D8).
- **Update and recovery.**
  - A/B partitions with try-before-you-buy.
  - UF2 over USB-C (family IDs: Arm secure 0xe48bff59). A drag-and-drop lands in the
    slot that is not preferred.
  - SWD from the Pi: OpenOCD with `bcm2835gpio` on the 3B and 4B, `linuxgpiod` on the
    5, with GPIO 24 and 25 set in the config.
  - Not used: the boot ROM's UART boot, which needs QSPI pins on the header.

## USB-C and power
- **USB-C.** A USB 2.0 receptacle (GCT USB4105) with 5.1 kohm CC pull-downs. The CC
  voltages go to ADC inputs: 0.70 to 1.16 V means 1.5 A advertised, 1.31 to 2.04 V
  means 3 A. ESD: TPD4E05U06 on D+/D-/CC, TPD1E10B06 on VBUS. The data pair goes to the
  RP2350's USB through 27 ohm series resistors.
- **Power mux.** A TPS2121 selects the Pi's 5 V (priority) or VBUS. It blocks reverse
  current both ways. It switches over in 5 us (comparator mode), cuts off above 5.75 V
  (protecting the 6 V LDO inputs), and carries the soft start and current limit (3.1 A
  typical, 2.6 A minimum, above the 2.3 A sum of datasheet maxima). The HAT never sources
  current into the Pi, so it is not a "Power HAT+". The schematic's budget is in
  `hardware/gpsdo-hat/design/notes_power.md`.
- **Rails.**

| Rail | Regulator | Load | Worst case | Steady |
|---|---|---|---|---|
| 5V_OCXO | TPS61089 6 V, LC filter, then TPS7A4701 | OCXO | 600 mA at 5 V (about 0.79 A from 5 V in) | 250 mA |
| 3V3 (always on) | TLV75733P (2 x 2 mm) | RP2350, flash, logic, translators (HAT side), TMP117 | 150 mA | 100 mA |
| 3V3_GNSS | TLV75733P (2 x 2 mm), enable | LC99T, antenna | 300 mA + 130 mA | 300 mA |
| 3V3_CLK | TPS7A9401 (1 A) | Si5340 VDDA/VDDO, LMK1C110x, TCXO, edge pickers, AS6500 x 2, 10 MHz drivers | 780 mA (datasheet maxima) | about 410 mA |
| 1V8_SYN | TPS7A9401 from 3V3_CLK | Si5340 core | 230 mA | 115 mA |
| 5V_REF | TPS7A4901 from the 6 V boost | REF7040, DACs, op-amps | 15 mA | 10 mA |

From 5 V that is 2.3 A summing datasheet maxima, about 1.8 A estimated at the OCXO's
start and about 1.3 A steady **(bench)**. The +3V3_GNSS regulator dissipates 0.6 to
0.84 W and is the hottest part after the OCXO: it gets copper area **(bench)**.
- **Pi supplies.** A Pi 5 on its 5 A supply carries this. A Pi 4B (3 A) and a Pi 3B
  (2.5 A) are marginal with the revised budget, so the firmware starts the OCXO only
  after the Pi has booted and its own load has settled. The USB-C port powers the HAT
  alone; it is not a second supply for a Pi-mounted HAT (the mux takes the Pi's 5 V
  first) **(bench: the Pi 4B under load with the OCXO starting)**.
- **USB-C sources.** A port advertising 1.5 A or 3 A runs everything. Default USB
  current runs only the 3.3 V rails: flashing works, and the OCXO stays off.

## Board
- **Outline.** HAT+: 65 x 56 mm with 3 mm corners. Four M2.5 holes (2.75 mm drill) at
  (3.5, 3.5), (61.5, 3.5), (3.5, 52.5) and (61.5, 52.5), with 6.2 mm lands not
  connected to ground. The 40-pin header is centred at (32.5, 52.5), origin bottom
  left. The optional camera and display cut-outs are dropped to free the bottom edge.
- **Height.** 16 mm spacers clear the Pi 5 Active Cooler (about 13.7 mm). The OCXO
  (12.5 mm), the receiver and its heatsink, and every IC and connector are on top.
- **Underside (revised 2026-12-12 at layout).** The top side cannot hold the board.
  - The OCXO, the receiver, the header, the SMAs and USB-C leave about 1,460 mm² on
    the top.
  - The remaining 470 parts need about 1,900 mm² packed solid.
  - Chip passives up to 0603 (at most 0.9 mm tall) and test pads therefore go underneath
    when the top has no room within 3 mm of their pins.
  - The 16 mm spacers leave about 2 mm above the Pi 5's cooler and more elsewhere, so
    they clear.
  - Decoupling capacitors under their ICs are the better layout anyway.
  - The cost is JLCPCB's double-sided assembly.
  - The alternative, a larger board, breaks the owner's "strict hat outline".
- **Stackup.** Six layers: JLCPCB JLC06161H-1080, 1.6 mm, with impedance control.
  - Why six: at 482 parts and 1,466 pads, the 4-layer board (JLC04161H-7628) did not
    route. Freerouting was still fanning out after nine passes, 145 pins short. The
    owner accepted either more layers or fewer parts (2026-12-12), and both are being
    done.
  - L1: parts and signals, ground pour. L2: solid ground. L3 and L4: signals and supply
    pours, routed crosswise. L5: solid ground. L6: parts and signals, ground pour.
  - Every outer trace is 0.076 mm (1080 prepreg) from its ground plane, so returns stay
    tight on both component sides.
  - 50 ohm line on L1: 0.13 mm wide with 0.20 mm gaps to the pour, close to a
    microstrip at this height (0.124 mm computed). Stitching vias every 2 mm or less.
    Confirm with JLCPCB's calculator before ordering.
- **Edges.** Nothing goes on the top edge (the header) or the right edge (the Pi's USB
  and Ethernet).
  - Left edge: the antenna SMA (y about 44, the LC99T inboard of it) and the GNSS PPS
    SMA (y about 30).
  - Bottom edge: USB-C (x about 12, the power stage in that corner), then the OCXO
    10 MHz, ensemble 10 MHz and ensemble PPS SMAs (x about 26, 39, 52).
  - SMAs: edge-launch, for 1.6 mm boards. The part is chosen in item B2 from what
    JLCPCB stocks.
- **Placement.**
  - The OCXO sits centre right, with no copper pour under it. Its EFC network and guard
    ring are on its left, away from the boost converter.
  - The receiver is top left, by the antenna.
  - The RP2350 is in the centre, near the header.
  - The TDCs and the Si5340 sit between the OCXO and the outputs.
  - Floorplan risk: the OCXO and the receiver take about 28% of the area, and five SMAs
    plus USB-C take most of two edges. Item R9 confirms the fit; the first things to
    go if it does not fit are the OCXO PPS read-back and the U.FL footprints.

## Error budget (locked, ensemble PPS vs GNSS time, after the loop)
| Source | Size | Handling |
|---|---|---|
| Receiver PPS, after sawtooth correction | < 13.6 ns 1 sigma per Quectel; sawtooth 0 to 15 ns from a 65.47 MHz timer | `$PSTMPPSDATA` quantization error (which pulse and what sign: **(bench)**); Kalman averaging |
| TDC single shot | 20 ps rms, INL 20 ps | averaging; INL calibration against the TCXO's uncorrelated phase |
| Edge picker and buffer delays | constant, about 1 to 3 ns, temperature-dependent | calibrated once per board; the read-back channels measure the output path continuously |
| Synthesizer phase step | about 1e-12 s per second of offset, at 1e-12 | none needed |
| OCXO between updates | ADEV <= 5e-11 at 1 s (specification) | the loop |
| EFC noise | about 1e-13 rms | none needed |

## What the hardware abstraction must offer (firmware items F2, L7)
- The AS6500: configuration over SPI, its FIFOs read on interrupt, and reference index
  plus stop time converted to exact OCXO time.
- The Si5340: register loads at boot (no NVM programming), output enables, and the
  fine-step registers for frequency and timed phase moves.
- The DAC8830s: 16-bit writes over SPI.
- The TMP117s over I2C.
- PIO programs: PPS pulse generation (OCXO PPS and ensemble PPS coarse) and the edge
  pickers' arm line.
- GPIO: receiver power, reset and boot; the UART switch; the XIN mux; the OCXO rail
  enable; the output gates; the attention line; LEDs.
- ADC: the CC lines, the antenna current and the rail monitors.
- Clocks: the XIN mux sequence and the PLL relock.

## Assumptions to verify on the bench (phase 15)
- **Receiver.** The sawtooth's sign and which pulse it belongs to; CLK_OUT's phase
  noise; whether the `$PSTMPPS` settings survive `$PSTMSAVEPAR` and a firmware update.
- **OCXO.**
  - Output waveform (the datasheet says HCMOS; one hobbyist sheet says sine) and its
    supply current.
  - The EFC gain of each salvaged unit, and the voltage that reaches 10 MHz on it.
- **Pi side.** SWDIO through the auto-direction translator; Pi 5 GPIO latency for the
  marker; whether a Pi 5 GPCLK pin can take a clock input.
- **Power and heat.**
  - The boost converter's spur at 10 MHz.
  - The LC99T's temperature under the heatsink, between the boards.
  - The Pi 3B's supply margin at the OCXO's start.
- **Parts.** AS6500 supply: LCSC has none and the factory lead time is 52 weeks or more.
  The TDC7200 is the fallback, with a PIO coarse count.
