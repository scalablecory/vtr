# R2: Raspberry Pi side of the GPSDO HAT (Pi 3B, 4B, 5; HAT+ outline; RP2350 on the HAT)

Researched 2026-12-12. "unverified" = not confirmed in a primary source in this pass.
Key sources (abbreviated below):
- [2835] BCM2835 ARM Peripherals, https://datasheets.raspberrypi.com/bcm2835/bcm2835-peripherals.pdf (s6.3)
- [2836] BCM2836 ARM-local peripherals (QA7), https://datasheets.raspberrypi.com/bcm2836/bcm2836-peripherals.pdf (s3.1)
- [2711] BCM2711 ARM Peripherals, https://datasheets.raspberrypi.com/bcm2711/bcm2711-peripherals.pdf (s5.4, ARM_CONTROL table 105, ch10)
- [RP1] RP1 Peripherals, https://pip.raspberrypi.com/documents/RP-008370-DS-rp1-peripherals.pdf (s2.5, table 4)
- [HAT+] HAT+ spec, build 2024-12-05 (6df06cc), https://datasheets.raspberrypi.com/hat/hat-plus-specification.pdf
- [HATmech] https://github.com/raspberrypi/hats/blob/master/hat-board-mechanical.pdf ; [HATguide] https://github.com/raspberrypi/hats/blob/master/designguide.md
- [clk2835] https://github.com/raspberrypi/linux/blob/rpi-6.12.y/drivers/clk/bcm/clk-bcm2835.c
- [clkrp1] https://github.com/raspberrypi/linux/blob/rpi-6.12.y/drivers/clk/clk-rp1.c
- [rp1dt] https://github.com/raspberrypi/linux/blob/rpi-6.12.y/arch/arm64/boot/dts/broadcom/rp1.dtsi
- [2712dt] .../arm64/boot/dts/broadcom/bcm2712.dtsi ; [283xdt] .../arm/boot/dts/broadcom/bcm283x.dtsi ; [2711dt] .../bcm2711.dtsi (same tree)
- [macb] https://github.com/raspberrypi/linux/blob/rpi-6.12.y/drivers/net/ethernet/cadence/macb_ptp.c
- [ovl] https://github.com/raspberrypi/linux/blob/rpi-6.12.y/arch/arm/boot/dts/overlays/README
- [docs] https://www.raspberrypi.com/documentation/computers/raspberry-pi.html
- [ocd5] https://github.com/openocd-org/openocd/blob/master/tcl/interface/raspberrypi5-gpiod.cfg ;
  [ocdcon] .../tcl/interface/raspberrypi-gpio-connector.cfg ; [ocdnat] .../raspberrypi-native.cfg

## 1. GPCLK and the arch timer on Pi 3B (BCM2837) and Pi 4B (BCM2711)

- Sources (CM_GPxCTL.SRC): 0 GND, 1 oscillator, 2 testdebug0, 3 testdebug1, 4 PLLA per, 5 PLLC per,
  6 PLLD per, 7 HDMI aux, 8-15 GND. [2711] table 99; same list in [2835] s6.3 and in [clk2835]
  `bcm2835_clock_per_parents` = gnd, xosc, testdebug0/1, plla_per, pllc_per, plld_per, pllh_aux.
- Divider: DIVI 12 bits integer, DIVF 12 bits fraction ([clk2835] gp0..2 `.int_bits=12, .frac_bits=12`).
  MASH field (CTL bits 10:9): 0 = integer division, 1 = 1-stage, 2/3 = 2/3-stage noise shaping.
  With MASH=0 output = source/DIVI exactly, min DIVI 1 ([2835] table 6-32, [2711] s5.4). The fractional
  mode works by dropping source pulses (output alternates between src/DIVI and src/(DIVI+1)) - unusable
  for a timing reference. Keep outputs <= 25 MHz under MASH ([2711] s5.4).
- Crystal frequencies: `clk_osc` 19.2 MHz in [283xdt] (Pi 3); overridden to 54 MHz in [2711dt]; 54 MHz
  in [2712dt] (Pi 5 SoC).
- Selecting the crystal with an integer divider: SRC=1, MASH=0, DIVI=N. Pi 3: 19.2 MHz/N (19.2, 9.6,
  6.4, 4.8, 3.2, 2.4, 1.2 MHz, ...). Pi 4: 54 MHz/N (54, 27, 18, 13.5, 10.8, 9, 6, ... 1 MHz at N=54).
  10 MHz is not an integer division of either. Driver path: `clk_set_parent(gp0, xosc)` + rate; whether
  the CCF picks MASH=0 when the division is exact is unverified - safest is to program CM_GP0CTL/DIV
  directly (password 0x5a) or verify with `vcgencmd`/a counter.
- GPCLK pins: GPCLK0 on GPIO4 (ALT0) and GPIO20 (ALT5); GPCLK1 GPIO5 / GPIO21; GPCLK2 GPIO6 ([2835]
  s6.2 table, [2711] s5.3). **Use GPCLK0 only:** [clk2835] marks gp1 and gp2 `CLK_IS_CRITICAL`
  ("Some GPIO clocks for ethernet/wifi PLLs are marked as critical (since some platforms use them)").
- Arch timer source: Pi 3 (BCM2836/7 local block): "the source of the timer can come from either the
  external crystal or from a [APB clock]" with a 32-bit prescaler, ratio = prescaler/2^31; 0x8000_0000
  gives ratio 1 ([2836] s3.1). Pi 4: ARM_CONTROL.PROC_CLK_TIMER "0 = select crystal clock" drives the
  "ARM core global system counter" via a prescaler ([2711] table 105).
- Observed rates: Pi 3 boot logs show "arch_timer: cp15 timer(s) running at 19.20MHz (phys)" and
  `clocksource: arch_sys_counter` (e.g. https://wiki.centos.org/SpecialInterestGroup(2f)AltArch(2f)Arm32(2f)RaspberryPi3.html,
  https://openbenchmarking.org/system/1712284-AL-JTRRSP3B705/rasp3b/dmesg); Pi 4 logs show 54.00MHz
  (https://lists.sel4.systems/hyperkitty/list/devel@sel4.systems/message/AILOBCCDGTXAP52ODYMGRCCSRBGAKBYO).
  Counter rate == crystal rate, so firmware sets prescaler ratio 1 and crystal select (inference from
  the matching rates; the firmware register values themselves unverified). The DT gives no
  clock-frequency for the timer ([283xdt]/[2711dt]); CNTFRQ comes from firmware.
- Linux clocksource: `arch_sys_counter` (rating 400) on both; the 1 MHz BCM2835 system timer
  (`clock-frequency = <1000000>` in [283xdt]) is also registered but lower rated (unverified rating).
- **Conclusion (3B, 4B):** GPCLK0 = crystal/N and CNTVCT = crystal x 1 come from the same oscillator
  with a fixed integer ratio. Counting GPCLK0 edges against the OCXO measures exactly the frequency
  error of CLOCK_MONOTONIC_RAW's hardware.

## 2. Pi 5 (BCM2712 + RP1)

- RP1 reference: "The reference clock is a 50MHz crystal input" ([RP1] s2.5; `clk_xosc` 50000000 in
  [rp1dt]). It is RP1's own crystal: "The RP1 found on Raspberry Pi 5 board needs an external crystal
  at 50MHz" (kernel patch, https://lists.infradead.org/pipermail/linux-arm-kernel/2024-November/980820.html).
  BCM2712 has its own 54 MHz `clk_osc` ([2712dt]). Two independent crystals.
- RP1 PLLs: CORE (VCO 2 GHz/1 GHz per DT, clk_sys 200 MHz), AUDIO (VCO 1.536 GHz), VIDEO ([RP1] s2.5).
- RP1 GPCLK generators clk_gp0..5, parents ([clkrp1]): gp0 {xosc, clksrc_gp1..5, pll_sys, i2s, adc,
  sys}; gp1 {sdio_timer, clksrc_gp0/2..5, pll_sys_pri_ph, adc, dpi, pwm0}; gp2 {sdio_alt_src, ...,
  pll_sys_sec, pll_video, audio_in, dpi, pwm0/1, mipi0_dpi, mipi1_cfg, sys}; gp3/gp4/gp5 have xosc.
  Divider 16-bit integer + 16-bit fraction ([clkrp1]). So GPCLK0 = 50 MHz xosc / N integer is possible
  (10 MHz at N=5; 1 MHz at N=50). Pins: GPCLK[0] GPIO4 (a0) and GPIO20 (a3); GPCLK[1] GPIO5 (a0),
  GPIO18 (a8), GPIO21 (a3); GPCLK[2] GPIO6 (a0) ([RP1] table 4). [rp1dt] defines pinctrl only for
  gpclk0 (GPIO4/20) and gpclk1 (GPIO5/18/21).
- **No 40-pin GPIO can output a clock derived from the BCM2712 54 MHz crystal**: all header pins are
  RP1 pins ([RP1] s3.1, "28 GPIO ... standard Raspberry Pi 40-pin GPIO connector"), and no RP1 clock
  parent is fed by BCM2712 (the PCIe refclock path is not a GPCLK parent in [clkrp1]).
- BCM2712 arch timer: `arm,armv8-timer` with no clock-frequency in [2712dt]; boot logs report 54 MHz
  (unverified in a primary doc: no public BCM2712 peripherals datasheet). Presumably from the 54 MHz
  crystal as on BCM2711 (unverified).
- Ethernet PHC: RP1 GEM (`raspberrypi,rp1-gem`, `cdns,macb`) takes `tsu_clk = RP1_CLK_ETH_TSU`,
  assigned 50 MHz ([rp1dt]); clk_eth_tsu parents = {xosc, pll_video_sec, clksrc_gp0..5}, 8-bit integer
  divider, max 50 MHz ([clkrp1]). Default: TSU = RP1 xosc /1. **So /dev/ptp0 on Pi 5 runs in RP1's
  50 MHz crystal domain, and GPCLK0 = xosc/N is phase-coherent with it.**
- External clock into the TSU (potentially important, **unverified**): [RP1] s3.1 lists "GPCLK -
  General-purpose clock input and output"; [rp1dt] says "GPIO derived clock sources. Each GPIO with a
  GPCLK function can drive its output from the respective GPCLK generator, and provide a clock source
  to other internal dividers. Add dummy sources here so that they can be overridden with overlays"
  (`clksrc_gp0..5`, disabled by default). If a GPCLK pin can act as an input, the HAT's 10 MHz could
  clock the TSU (PHC locked to the OCXO; 100 ns tick, sub-ns via the TSU increment). Needs a bench test.
- PHC features: [macb] `n_ext_ts = 0, n_per_out = 0, n_pins = 0, pps = 1`, `gem_ptp_enable()`
  returns -EOPNOTSUPP. No external timestamp (EXTTS) input or periodic output on Pi 5. Packet HW
  timestamping works (Canonical guide: https://canonical-industrial-documentation.readthedocs-hosted.com/en/latest/iot-communication-protocols/how-to/rpi5-ptp-time-sync).
- GPIO capture on Pi 5: RP1 has PIO (PIO[0..27] on a7, [RP1] table 4; clocked from clk_sys 200 MHz =
  RP1 PLL from xosc) and "Timebase generators ... for debouncing GPIO events" ([RP1] s1). A PIO program
  could timestamp a PPS edge in clk_sys cycles (5 ns), i.e. in the RP1/PHC domain - feasibility via
  Linux piolib unverified. Interrupt path: GPIO IRQ crosses PCIe to BCM2712; latency figures unverified.
- CM4/CM5 note (not our target): the CM4 BCM54210PE PHY has PTP with SYNC_IN/OUT (Jeff Geerling,
  https://www.jeffgeerling.com/blog/2022/ptp-and-ieee-1588-hardware-timestamping-on-raspberry-pi-cm4/).
  The Pi 5 board's PHY event pins are not on the header (unverified).

## 3. PPS into Linux

- Overlays [ovl]: `pps-gpio` (gpiopin default 18, assert_falling_edge, capture_clear, pull);
  `pps-rp1` for Pi 5 (pin default 18, pull-none/up/down, `schmitt-trigger`). Both are the pps-gpio
  driver: timestamp taken in the IRQ handler with the system clock (CLOCK_REALTIME), not hardware.
- Reported figures (anecdotal): Pi 5 + GNSS PPS via chrony, PPS std dev 637-770 ns, offset sd
  374-512 ns, RMS offset 48.5 ns indoors / 363 ns near a window
  (https://austinsnerdythings.com/2025/02/14/revisiting-microsecond-accurate-ntp-for-raspberry-pi-with-gps-pps-in-2025/).
  Pi 3/4 comparable sub-us figures are folklore; no measured Pi 3 vs 4 vs 5 comparison found (unverified).
- Hardware GPIO-edge timestamping: none on BCM2837/BCM2711 GPIO. Pi 5: none exposed (GEM has no EXTTS
  in [macb]); PIO capture is the only on-chip candidate (unverified). TimeHAT-style designs add an
  Intel i226 with SDP pins for this (https://tindie.com/products/timeappliances/timehat-2).

## 4. HAT+ mechanical and electrical

- Spec version: HAT+ specification build 2024-12-05 (6df06cc) [HAT+]. Original HAT spec deprecated.
- Outline [HATmech]: 65 x 56 mm (56.5 mm for SMT-style GPIO header), 3 mm corner radius; four M2.5 holes
  drilled 2.75 +/- 0.05 mm, land min 6.2 mm, ideally non-plated, if plated isolated (not GND); holes
  3.5 mm from edges, 58 x 49 mm pitch. 40-way header centred on the top hole line, centre 29 mm from
  the left hole (32.5 mm from the left edge). Example cutouts: display flex 5 x 17 mm on the left edge
  (19.5 mm from bottom), camera slot 2 x 17 mm at 45 mm (Sense HAT: 50 mm), 11.5 mm from bottom.
  HAT+ minimum: at least one hole aligned; "should not foul" Pi 4/5 PoE headers ([HAT+] ch7).
- PoE headers ([HAT+] fig 4): both near the right-hand hole column (~58 mm from the left hole); Pi 4
  PoE header 42.86 mm above the bottom hole line (just below the top-right hole); Pi 5 PoE header
  6 mm above the bottom hole line (just above the bottom-right hole). Keep both clear of tall parts
  (exact pad footprint unverified; read the Pi 4/5 mechanical drawings).
- Pi 5 PCIe FFC: M.2 HAT+ uses a 10 x 16.5 mm notch in the bottom edge, 47.5-57.5 mm from the left
  edge, plus a 5 x 18 mm left-edge cutout 17.5 mm from the top ([HAT+] fig 3). "should not interfere
  with access to camera, display, and PCIe flex connectors."
- Height under the board: "provide at least 15mm board-to-board spacers; 16mm spacers are ideal" for
  the Active Cooler; with bottom-side components "use even larger spacers" ([HAT+] ch7). No explicit
  max component height is given; budget bottom-side parts against the Active Cooler top (unverified
  number; take from the Active Cooler drawing).
- ID EEPROM ([HAT+] ch3): only an EEPROM and 3.9 kOhm pull-ups to 3.3 V on ID_SD/ID_SC (GPIO0/1).
  24Cxx 3.3 V, 16-bit addressing, WP pin protecting the whole array (avoid some Microchip variants),
  no clock stretching, 100 kHz. Recommended CAT24C32 (4 KB). WP to a test point pulled up with 1 kOhm.
  Address 101_00XY: 0x50 standard (ours), 0x51 stackable (no GPIO2-27), 0x52/0x53 power HAT+ mode0/1.
  Content: header (signature "R-Pi", version 0x02), vendor atom (uuid, pid, pver, strings), DT overlay
  name atom ("vendor-product"); firmware loads that overlay from /boot/firmware/overlays.
- Power ([HAT+] ch2, ch6): HAT+ "must be electrically compatible with the STANDBY power state, where
  the 5V power rail is powered, but the 3.3V rail is not" (Pi 4 and later) and must not assume 5 V/3.3 V
  sequencing. Board powering the Pi = Power HAT+ (>= 3 A at 5.1 V, 5 A recommended, must only source);
  the `/chosen/power` `hat_current_supply` (mA) property belongs to Power HAT+ overlays only.
  Legacy back-power rules [HATguide]: 5 V +/- 5 %, ideal-diode/duplicate-power protection, never feed
  the 3.3 V pins. We should be a consumer, not a Power HAT+.
- Current budget [docs]: PSU / max USB peripheral / typical bare-board: Pi 3B 2.5 A / 1.2 A / 400 mA;
  Pi 4B 3.0 A / 1.2 A / 600 mA; Pi 5 5.0 A / 1.6 A (600 mA on a 3 A supply) / 800 mA. Pi 5 fan
  "pulls from the same current limit as USB peripherals". The header 5 V pins tap the input rail
  (no separate limit documented; unverified); HAT budget = PSU - board - USB. GPIO: 16 mA per pin,
  50 mA total; 3.3 V rail designed for ~3 mA per GPIO [docs]. 3.3 V rail spare current: no official
  figure (unverified) -> generate the HAT's 3.3 V from 5 V.

## 5. GPIO functions and proposed allocation

Functions (BCM numbering; physical pin in brackets). Sources: [2835]/[2711] alt tables, [RP1] table 4, [ovl].
- UART: GPIO14/15 [8/10] on all. Pi 3: PL011 serves Bluetooth, header gets the mini UART (baud tied
  to core clock) unless `dtoverlay=disable-bt`/`miniuart-bt` (unverified detail). Pi 4 extra UARTs:
  uart2 GPIO0-3, uart3 GPIO4-7, uart4 GPIO8-11, uart5 GPIO12-15. Pi 5: uart0 14/15, uart1 0/1, uart2
  4/5, uart3 8/9, uart4 12/13 (CTS/RTS on the next two) [ovl].
- SPI0 GPIO8-11 (+CE1 GPIO7) all. SPI1 (aux) GPIO16-21 on 3B/4B; Pi 5 SPI1 GPIO18-21, CS 16/17/27.
- I2C1 GPIO2/3 [3/5], on-board ~1.8-2 kOhm pull-ups. GPIO0/1 reserved for ID EEPROM.
- GPCLK0 GPIO4 [7] all (GPCLK1/2 GPIO5/6 [29/31]: critical internally on 3B/4B; GPCLK1/2 on Pi 5).
- PWM: GPIO12/13 [32/33], GPIO18/19 [12/35] (Pi 5 PWM0 ch0-3 on 12-15, 18/19).
- SWD by bit-banging: [ocdnat] `bcm2835gpio` "Supports all models ... up to Raspberry Pi 4 B";
  [ocd5] `linuxgpiod` for Pi 5, ~800 kHz writes / 360 kHz reads, warns to set pcie_aspm=performance.
  Both source [ocdcon]: SWCLK GPIO11 [23], SWDIO GPIO8 [24] ("GPIO 25 (pin 22) previously used for
  TMS/SWDIO is pulled-down by default" - the older Pico-guide wiring was GPIO24/25). Pins are
  overridable with `adapter gpio swclk/swdio`. There is no `raspberrypi5-gpiod.cfg` in raspberrypi's
  own openocd fork (sdk-2.0.0); it is upstream openocd only.

Proposed allocation (works unchanged on 3B/4B/5):

| Signal | GPIO [pin] | Notes / conflicts |
|---|---|---|
| ID_SD / ID_SC | 0/1 [27/28] | EEPROM only (HAT+ rule) |
| UART Pi TX -> HAT RX / HAT TX -> Pi RX | 14/15 [8/10] | Pi 3: needs disable-bt for PL011; Pi 5 = uart0 |
| SPI0 MOSI/MISO/SCLK/CE0 | 10/9/11/8 [19/21/23/24] | conflicts with default openocd SWD pins (8/11) - we move SWD |
| I2C1 (alternative/aux) | 2/3 [3/5] | optional; 1.8 k pull-ups on Pi |
| PPS GNSS -> Pi | 18 [12] | pps-gpio/pps-rp1 default; loses SPI1 CE0, PWM0, PCM_CLK |
| PPS ensemble -> Pi | 23 [16] | free on all models |
| Pi GPCLK0 -> HAT | 4 [7] | conflicts with Pi 4 uart3 TX, Pi 5 uart2 TX |
| 10 MHz OCXO -> header | 5 [29] | Pi 5 GPCLK1 input candidate (TSU source, unverified); Pi 3/4: plain input (never select ALT0 there) |
| 10 MHz ensemble -> header | 6 [31] | Pi 5 GPCLK2 candidate (no pinctrl in rp1.dtsi); same caveat |
| SWDIO / SWCLK | 24/25 [18/22] | pad default pull-down: fit ~10 k pull-up on SWDIO at the RP2350 |
| RP2350 RUN | 26 [37] | open-drain from the Pi, pull-up on the HAT |
| EEPROM WP | test point | 1 k pull-up, not on the header |

Conflicts to note: 10 MHz on GPIO5/6 radiates near the header; series-terminate and gate it off (HAT
buffer enable) until the overlay claims the pin. GPIO 4-7 are uart2/3 on Pi 4/5; 12-15 uart4/5;
SPI1 is unusable with PPS on 18. All HAT->Pi drivers must be Ioff-buffered or powered from Pi 3V3
(STANDBY: Pi 3.3 V off while the HAT's OCXO stays on 5 V).

## Implications for the HAT (cross-timestamp per model)

- **Pi 3B / 4B:** GPCLK0 (crystal/N, MASH=0) and the arch counter are the same crystal at a fixed
  integer ratio. The RP2350 can time GPCLK0 edges against the OCXO (with PIO input capture, sub-ns
  with interpolation) and report the Pi crystal's fractional frequency error and a phase anchor.
  PPS-to-GPIO then only has to resolve which GPCLK0 cycle corresponds to the IRQ timestamp
  (pick N so the GPCLK period exceeds the IRQ latency spread of a few us: Pi 4 N=540 gives 100 kHz,
  10 us; Pi 3 N=192 gives 100 kHz; DIVI allows N up to 4095). Result: the kernel's
  CLOCK_MONOTONIC_RAW can be mapped to GNSS/OCXO time with ns-level frequency and sub-us phase,
  better than pps-gpio alone because the phase is carried by the clock, not by IRQ latency.
- **Pi 5:** header clocks are RP1-domain (50 MHz xosc). GPCLK0 = xosc/N gives a precise
  measurement of the **PHC (/dev/ptp0) frequency**, not of the arch timer. The arch counter (54 MHz
  BCM2712 crystal) is reachable only through software cross-timestamps: PTP_SYS_OFFSET(_PRECISE?) on
  the GEM PHC (macb supports gettimex64? unverified) or pps-gpio IRQ timestamps. So: PHC <-> OCXO
  exactly via GPCLK; PHC <-> system clock via phc2sys-style reads (few hundred ns, unverified).
  Bonus if verified: feeding the OCXO 10 MHz into a GPCLK input to clock the TSU would make the PHC
  itself OCXO-locked (a hardware-disciplined PTP grandmaster without servo).
- **All:** the 10 MHz outputs on header pins are useful for Pi 5 experiments only; on 3B/4B nothing
  on-chip can consume them (no clock input mux reachable). Keep the ID EEPROM at 0x50 with the overlay
  name selecting per-model behaviour via overlay_map ([HAT+] ch3).
