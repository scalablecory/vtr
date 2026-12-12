# R5: analog and power parts for the GPSDO HAT

Research 2026-12-12. Facts with a URL were read from that datasheet (pdftotext + grep,
copies in `scratchpad/dl/r5/`). analog.com timed out from this machine (curl and WebFetch),
so **every ADI/Linear/Maxim figure below is from memory and marked "unverified"**. That
is one reason the recommendations lean towards TI parts. Prices are rough single-unit
figures and are unverified unless a source is given.

OCXO numbers used throughout: EFC slope K ≈ 1e-6 /V. Units need 1.7–2.7 V. Supply
sensitivity is 2 ppb per 5 % (250 mV), which is **8e-12 per mV** on the 5 V rail.

## 1. EFC control chain

### Candidates (0.1–10 Hz noise is the figure that matters)

| Part | Type | Key specs | Status | Source |
|---|---|---|---|---|
| **DAC8830** (TI) | 16-bit, unbuffered R-2R | INL ±0.5 typ / ±2–4 LSB max (grade); gain drift ±0.1 ppm/°C; zero-code drift ±0.05 ppm/°C; output impedance 6.25 kΩ; noise 10 nV/√Hz; VREF 1.25 V..VDD; ref input ≥9 kΩ; VDD 2.7–5.5 V; SOIC-8 | Active (DAC8830IBD/ICD) | https://www.ti.com/lit/ds/symlink/dac8830.pdf |
| DAC80501 (TI) | 16-bit buffered | 1 LSB INL max; 0.1–10 Hz output noise 14 µVpp (midscale, 5.5 V, ext 2.5 V REFIO); FS-error TC ±2 ppm FSR/°C; int ref 2.5 V 5 ppm/°C, 14 µVpp; gain 1×/2× and REF-DIV; VSSOP-10/WSON-8 | Active | https://www.ti.com/lit/ds/symlink/dac80501.pdf |
| DAC8562 (TI) | dual 16-bit buffered | INL ±4 typ / ±12 LSB max; DAC noise 2.6 µVpp (0.1–10 Hz, midscale); int ref 2.5 V 4 ppm/°C with 12 µVpp noise; gain drift ±1 ppm/°C | Active | https://www.ti.com/lit/ds/symlink/dac8562.pdf |
| DAC8551 (TI) | 16-bit buffered | relative accuracy now ±12 LSB max (revised from ±8) | Active | https://www.ti.com/lit/ds/symlink/dac8551.pdf |
| AD5693R / AD5683R (ADI) | 16-bit, 2.5 V int ref, I2C/SPI | ~2 ppm/°C ref; 0–2.5 V or 0–5 V — **unverified** | – | https://www.analog.com/media/en/technical-documentation/data-sheets/AD5693R_5692R_5691R_5693.pdf |
| AD5541A (ADI) | 16-bit unbuffered (DAC8830 equivalent) | **unverified** | – | https://www.analog.com/media/en/technical-documentation/data-sheets/AD5541A.pdf |
| AD5791 (ADI) | 20-bit, ±1 LSB | about $40–60 and needs ±rails and a reference buffer — **unverified**; not needed here (see the budget) | – | https://www.analog.com/media/en/technical-documentation/data-sheets/ad5791.pdf |

| Reference | Key specs | Status | Source |
|---|---|---|---|
| **REF7040** (TI, 4.096 V) | 0.1–10 Hz noise 0.25 ppm p-p (about 1.0 µVpp at 4.096 V); 2 ppm/°C max (DGK, −40..85 °C), 4.2 ppm/°C (−40..125); long-term 27 ppm/250 h and 37 ppm/1000 h (DGK), 15/35 ppm (FKH LCCC); hysteresis 33–35 ppm (DGK); dropout 250 mV at 5 mA; VIN up to 18 V; IQ 4 mA typ / 6.5 mA max; 1–100 µF output cap; EN pin | REF7040QDGKR Active | https://www.ti.com/lit/ds/symlink/ref70.pdf |
| REF6241 (TI, 4.096 V, buffered) | 3 µVpp/V (about 12 µVpp); 3 ppm/°C (0–70 °C) | Active | https://www.ti.com/lit/ds/symlink/ref6241.pdf |
| REF35 (TI) | 3.8 ppm p-p; 12 ppm/°C; 40 ppm/1000 h; too noisy | Active | https://www.ti.com/lit/ds/symlink/ref35.pdf |
| REF5040 (TI) | widely stocked at LCSC (C2876407) and in JLC's parts library (C2157075, the AIDGKR); about 3 µVpp/V and 3 ppm/°C — **unverified** (TI URL 404s) | Active | https://lcsc.com/datasheet/lcsc_datasheet_2409292132_Texas-Instruments-REF5040IDGKR_C2876407.pdf |
| ADR4540 / LTC6655-4.096 (ADI) | about 1–1.3 µVpp and 2 ppm/°C — **unverified** (site unreachable) | – | analog.com |

| Op-amp | Key specs | Source |
|---|---|---|
| **OPA2387** (dual) | zero-drift; 0.1–10 Hz 177 nVpp; VOS ±2 µV max; drift ±0.012 µV/°C max; IB ±30 pA typ / ±150 pA max (±200 pA over temperature); VS 1.7–5.5 V; RRIO; 570 µA per amp; VSSOP-8 Active; listed at JLC (C2861203) | https://www.ti.com/lit/ds/symlink/opa2387.pdf |
| OPA388 / OPA2388 | 0.14 µVpp 0.1–10 Hz; 2.5–5.5 V; RRIO | https://www.ti.com/lit/ds/symlink/opa388.pdf |
| OPA2187 | 0.4 µVpp; VS 4.5–36 V; but **VCM tops out at V+ − 2 V**, which leaves no margin for a 2.7 V EFC on a 5 V rail; rejected | https://www.ti.com/lit/ds/symlink/opa2187.pdf |
| ADA4522 / LTC2057 | 55 V zero-drift parts — **unverified**; not needed at 5 V | analog.com |

### Recommended topology (both DACs ratiometric to one reference)

```
            REF7040 (4.096 V) ──┬─────────────────┐
                                │                 │
  SPI ─► DAC8830 #1 (coarse)  OPA2387A  ─ Rc 1.00 kΩ ─┐
  SPI ─► DAC8830 #2 (fine)    OPA2387B  ─ Rf 100 kΩ ──┴─ S ─ 47 kΩ ─┬─ OPA387/388 ─ 100 Ω ─ EFC
                                                                   2.2 µF C0G (or PPS film)
```
- EFC = a·Vc + (1−a)·Vf with a = Rf/(Rc+Rf) = 0.9901. The coarse DAC spans 0–4.06 V.
  The fine DAC adds 0.0099 × 4.096 V = 40.6 mV, or **±20 mV (±20 ppb)**.
- Step size: coarse LSB is 62 µV, or 6.2e-11. Fine LSB is 0.62 µV, or **6.2e-13**.
  The fine span is about 650 coarse LSBs, so the two overlap with plenty of margin.
  16 bits of fine resolution is enough; the AD5791 (20-bit) buys nothing.
- Filter: 47 kΩ with 2.2 µF gives τ ≈ 0.1 s (fc ≈ 1.5 Hz). A corner **well below 1 Hz is not needed**.
  The GPSDO loop time constant (100–1000 s) is set in firmware. The RC only removes DAC
  update glitches and wideband noise. Below about 0.1 Hz it attenuates nothing, so it cannot
  reduce 1/f noise. A corner at 0.01 Hz would need around 1 MΩ with 10 µF, which brings in
  bias-current, capacitor-leakage and dielectric-absorption errors.
  With the OPA387's IB (30 pA typ, 200 pA max) through 47 kΩ, the offset is 1.4 µV typ and
  9.4 µV max. That is a static 1e-12 to 1e-11, and the loop calibrates it out.
  Avoid X7R in this path: it is microphonic, piezoelectric and has dielectric absorption.
- Supply the reference, the DACs and the op-amps from a dedicated AVDD5 of 5.0 V
  (section 2). The REF7040 needs VIN ≥ 4.096 V + 250 mV. The OPA2387 is limited to 5.5 V.
  The DAC8830 needs VREF ≤ VDD.
- Firmware clamps EFC at ≤ 4.0 V (the OCXO input limit). At power-up the DAC8830 output is
  at code 0. Hold EFC at a stored centre value once AVDD5 is up.

### Noise budget, 0.1–10 Hz, at EFC ≈ 2.2 V, K = 1e-6/V

| Source | µVpp at EFC pin | Fractional p-p |
|---|---|---|
| REF7040: 0.25 ppm × 2.2 V (ratiometric, scales with the code) | 0.55 | 5.5e-13 |
| DAC8830 coarse: 10 nV/√Hz × √9.9 ≈ 31 nVrms (×6.6) | 0.21 | 2.1e-13 |
| OPA2387A coarse buffer | 0.18 | 1.8e-13 |
| Fine path (DAC, buffer, ref) × 0.0099 | <0.01 | <1e-14 |
| 47 kΩ thermal noise (about 28 nV/√Hz, band-limited by the RC) | ~0.15 | 1.5e-13 |
| OPA387/388 output buffer | 0.14–0.18 | 1.6e-13 |
| **RSS** | **≈0.66** | **≈6.6e-13 p-p (≈1e-13 rms)** |

For comparison: DAC80501 as the coarse DAC adds 14 µVpp, or 1.4e-11 p-p. DAC8562 adds
2.6 µVpp, or 2.6e-12. REF5040 adds about 6.6 µVpp at 2.2 V, or 6.6e-12 (unverified). Those
are comparable to or worse than a good OCXO's 1 s stability. That is why the unbuffered
DAC8830 and the REF70 are the coarse-path choice. On the attenuated fine path any of them would do.

### Drift budget (per °C at the board)

- REF7040: 2 ppm/°C × 2.2 V = 4.4 µV/°C, or **4.4e-12/°C (dominant)**. It cancels only
  in the ratio between the two DACs, not in the absolute EFC. Mitigations: put the
  reference near a TMP117 and log or compensate in firmware. Reference long-term drift
  (37 ppm/1000 h, about 81 µV at 2.2 V, or 8e-11) is corrected by the loop. It only matters for holdover.
- DAC8830: gain drift 0.1 ppm/°C × 2.2 V plus zero drift 0.05 ppm × 4.096 V ≈ 0.4 µV/°C, or 4e-13.
- OPA2387 VOS drift: ≤0.012 µV/°C per amp, negligible.
- Summing-resistor ratio: ∂EFC = (Vc − Vf)·a(1−a)·δ(Rf/Rc). With 25 ppm/°C mismatch and
  |Vc − Vf| ≤ 2 V that is ≤0.5 µV/°C (5e-13). If firmware keeps the fine DAC near the
  coarse voltage (re-centre the coarse DAC when the fine one nears an end), it is about
  0.04 µV/°C. Use 0.1 % 25 ppm thin-film (10 ppm is better) resistors, placed together.
- OCXO supply (section 2): the OCXO's sensitivity is 8e-12/mV, so LDO drift matters as much as the reference.

**Recommendation:** 2× DAC8830 (one BOM line, SPI, about $12–17 each; JLC lists C42816,
C527455, C390085 with thin stock), REF7040QDGKR (about $9–15; **not stocked at LCSC** in
DGK; Digi-Key/Mouser), OPA2387 + OPA387 (or OPA388). Budget alternative for the fine DAC:
DAC80501 (buffered, needs no op-amp; external REFIO from the REF7040).

## 2. OCXO 5 V rail

The Pi's 5 V can sit anywhere from 4.75 to 5.25 V, and it moves with the Pi's load. At
8e-12/mV it cannot feed the OCXO directly. Use a boost to 5.5 V, then a very-low-noise LDO to 5.00 V.

| Part | Key specs | Status | Source |
|---|---|---|---|
| **TPS7A94** LDO | 1 A; 0.46 µVrms (10 Hz–100 kHz); PSRR 102 dB at 100 Hz, 78 dB at 100 kHz, 50 dB at 1 MHz; dropout 150 mV at 1 A; **VIN 1.7–5.7 V**; VOUT 0–5.5 V set by NR/SS current × R; NR/SS current accuracy ±1 % (1.2–5.1 V, over line, load and temperature); current limit 0.96/1.04/1.12 A; CNR/SS 1–100 µF gives soft start; EN/UV; PG; WSON-10 | TPS7A9401DSCR Active; not found at JLC | https://www.ti.com/lit/ds/symlink/tps7a94.pdf |
| TPS7A47 LDO | 3–36 V in; 1 A; dropout 307 mV at 1 A; 4.17 µVrms; VQFN-20 | Active | https://www.ti.com/lit/ds/symlink/tps7a47.pdf |
| TPS7A49 | 150 mA only; too small | Active | https://www.ti.com/lit/ds/symlink/tps7a49.pdf |
| LT3045 / LT3042, ADM7150 | LT3045 is 500 mA, which is **below the 600 mA start current**; ADM7150 is 800 mA — **unverified** | – | analog.com |
| **TPS61022** boost | VIN 0.5–5.5 V; VOUT 2.2–5.5 V; 8 A valley limit; 1 MHz; **MODE pin sets forced PWM**; pass-through when VIN > VOUT; true disconnect; 700 µs soft start | Active | https://www.ti.com/lit/ds/symlink/tps61022.pdf |
| TPS61023 boost | as above, 3.7 A valley, auto-PFM only, SOT-563 | Active | https://www.ti.com/lit/ds/symlink/tps61023.pdf |
| TPS61089 boost | VIN 2.7–12 V; VOUT 4.5–12.6 V; 200 kHz–2.2 MHz set by resistor; 4 ms soft start; FPWM variant | Active | https://www.ti.com/lit/ds/symlink/tps61089.pdf |
| TPS61178 boost | VIN 2.7–20 V; VOUT 4.5–20 V; up to 2.2 MHz; **external clock sync** on FREQ/SYNC; load-disconnect gate driver | Active | https://www.ti.com/lit/ds/symlink/tps61178.pdf |
| TPS63070 buck-boost | 2–16 V in, 2.4 MHz; needs an LDO after it anyway | Active | https://www.ti.com/lit/ds/symlink/tps63070.pdf |
| MT3608 | 1.2 MHz, 2 A switch, very cheap, a basic part at LCSC — **unverified**; noisy PFM | – | – |

**Recommendation:** TPS61022 in forced PWM at 5.5 V, then an LC post-filter (ferrite plus
22 µF), then TPS7A94 at 5.00 V (thin-film 10 ppm RSET; CNR/SS about 4.7 µF for low noise
and a slow ramp). The EN of the boost and the EN/UV of the LDO come from the MCU's
"OCXO_EN" with a pull-down, so the OCXO is off by default.

- The 5.5 V output is close to the TPS7A94's 5.7 V VIN maximum. Check the boost's tolerance
  (±2.5 % ref) and its overshoot. If the margin is too thin, switch to TPS61089 at 6.0 V
  with TPS7A47 (dropout 307 mV).
- Switching frequency: at 1 MHz, the 10th harmonic falls on 10 MHz, and because the boost
  is free-running the spur offset wanders with temperature. The defences are the LDO
  (50 dB at 1 MHz, less above), the LC filter, the OCXO's internal regulation and layout.
  A cleaner option is TPS61178 synced to an RP2350 clock derived from the OCXO
  (10 MHz/5 = 2 MHz, or /8 = 1.25 MHz). The harmonics are then coherent with 10 MHz and
  show up as a fixed phase offset rather than a moving spur. I would accept TPS61022
  first and keep sync as the fallback.
- AVDD5 for the reference, DACs and op-amps: a second LDO from the 5.5 V boost output,
  TPS7A20 set to 5.0 V (VIN up to 6.0 V, VOUT up to 5.5 V, 7 µVrms), so OCXO current
  steps never reach the reference.
- LDO drift is unverified: the TPS7A94 states only "1 % over line, load and temperature".
  If its tempco is about 20–50 ppm/°C, that is 0.1–0.25 mV/°C at 5 V, or 1–2e-12/°C via
  supply sensitivity. Place it on the quiet side and measure it.

## 3. 3.3 V rails and the RP2350 core

| Rail | Part | Specs | Source |
|---|---|---|---|
| 3V3 digital (RP2350, flash, GNSS module, antenna) | **TLV757P** (TLV75733P) | 1 A; VIN 1.45–5.5 V; dropout 425 mV max at 1 A (3.3 V); 1 % | https://www.ti.com/lit/ds/symlink/tlv757p.pdf |
| 3V3 analog/clock (TCXO, PLL or clock buffer, ADC ref) | **TPS7A20** (3.3 V) | 300 mA; 7 µVrms with no NR cap; PSRR 95 dB at 1 kHz; VIN 1.6–6.0 V; dropout 140 mV at 300 mA; ±1.5 % | https://www.ti.com/lit/ds/symlink/tps7a20.pdf |
| alternative | LP5907 | 250 mA, VIN 2.2–5.5 V; TI points to the TPS7A20 as its newer replacement | https://www.ti.com/lit/ds/symlink/lp5907.pdf |
| alternative | ADP150/ADP151 | about 9 µVrms, 150/200 mA — **unverified** | analog.com |

RP2350 1.1 V core (internal switching regulator): the RP2350 hardware design guide lists
**L1 = Abracon AOTA-B201610S3R3-101-T** (3.3 µH, 0806/2016, polarity dot, reeled with every
part facing the same way; orientation matters to regulator performance). C6, C7 and C9 are
4.7 µF 0402. VREG_AVDD is filtered with **33 Ω + 4.7 µF**, since it draws about 200 µA and
is noise-sensitive. Copy its layout exactly. Source:
https://datasheets.raspberrypi.com/rp2350/hardware-design-with-rp2350.pdf

Both 3.3 V LDOs are fed from the mux output (5 V). They dissipate (5.25 − 3.3) V × I, which
is about 0.4 W at 200 mA and acceptable. A buck such as the TPS562201 (VIN ≥ 4.5 V) is an
option if heat on the HAT becomes a problem.

## 4. USB-C sink, ESD, power mux and inrush

- **CC:** discrete 5.1 kΩ Rd on CC1 and CC2. Read each CC with an RP2350 ADC pin through
  about 10 kΩ (both pins stay below 2.04 V with Rd present). Type-C UFP detection windows,
  from TUSB320 table: default 0.25–0.61 V, **1.5 A 0.70–1.16 V**, 3 A 1.31–2.04 V
  (https://www.ti.com/lit/ds/symlink/tusb320.pdf). Enable the OCXO only if
  CC ≥ 0.70 V (with hysteresis) or the Pi's 5 V is present. Simple and free.
  Alternative: TUSB320 (I2C 0x60/0x61 by ADDR pin, or GPIO mode with OUT1/OUT2 giving the
  current mode; Rd 5.1 kΩ internal; X2QFN-12, Active). Its only advantage is that it does
  not depend on the firmware. The FUSB302 and TPS25750 are PD controllers and overkill here.
- **ESD:** TPD4E05U06 on D+, D−, CC1 and CC2 (0.42–0.5 pF, IEC ±12 kV contact,
  https://www.ti.com/lit/ds/symlink/tpd4e05u06.pdf). Alternative: USBLC6-2SC6 (D+/D− plus
  a VBUS clamp, 3.5 pF, https://www.st.com/resource/en/datasheet/usblc6-2.pdf), which costs
  cents and is a basic part at LCSC. VBUS TVS: TPD1E10B06 (VRWM ±5.5 V, ±30 kV, 12 pF,
  https://www.ti.com/lit/ds/symlink/tpd1e10b06.pdf) or a 5 V SMF-type TVS.
- **Power mux:** **TPS2121** (IN1 = Pi 5 V with priority, IN2 = VBUS). Specs: 2.8–22 V
  (24 V abs max), 56 mΩ, ideal-diode reverse blocking, adjustable OV and priority
  thresholds, adjustable soft start (SS), and output current limit ILM on both channels
  (RILM 85 kΩ gives 1/1.5/2 A min/typ/max; 46.4 kΩ gives 2/2.5/3 A). VQFN-HR-12, Active.
  https://www.ti.com/lit/ds/symlink/tps2121.pdf
  It blocks VBUS→Pi and Pi→VBUS. Its soft start plus ILM also handles inrush, so **no
  separate eFuse is needed**. Choose RILM of about 65 kΩ (about 2 A typ; interpolated,
  unverified). The 85 kΩ setting is too low: its 1.0 A minimum is below the 1.1 A
  worst-case draw. About 65 kΩ keeps the limit above that draw and below the Pi's 2.5 A.
  - Alternatives: TPS2116/LM66200 (1.6–5.5 V, 2.5 A, 40 mΩ, **6 V abs max**, too close to
    VBUS transients, no current limit; https://www.ti.com/lit/ds/symlink/tps2116.pdf,
    https://www.ti.com/lit/ds/symlink/lm66200.pdf). TPS2117 (4 A, 20 mΩ, same 5.5 V class).
    Or a TPS25947/TPS2595 eFuse per input plus an ideal diode
    (https://www.ti.com/lit/ds/symlink/tps25947.pdf, .../tps2595.pdf), which needs more parts.
- **Raspberry Pi rules:** the HAT+ spec says a HAT that supplies power through the 5 V pins
  is a "Power HAT+" that "must only source current and tolerate accidental use while
  connected to USB-C power". A HAT+ must also work in STANDBY, where 5 V is on and 3.3 V is off
  (https://datasheets.raspberrypi.com/hat/hat-plus-specification.pdf). This HAT never sources
  the Pi, so it is not a Power HAT+, and the TPS2121 makes that structural. The legacy guide
  notes that the Pi 3B+, 4B and Zero have no input ideal diode
  (https://github.com/raspberrypi/hats/blob/master/designguide.md).
  Further consequences:
  - In USB-only operation the Pi may be unpowered or in STANDBY. Every RP2350→Pi signal
    needs a buffer with Ioff (power-off isolation) powered from the Pi's 3V3, or a series
    resistor and open drain, so the HAT does not back-power the Pi through its GPIO
    protection diodes. The ID EEPROM is powered from the Pi's 3.3 V.
  - The OCXO's 1.1 A start draw from the Pi's 5 V is fine with the 3 A (Pi 4) and 5 A or
    3 A (Pi 5) supplies. It is marginal on a Pi 3B with a 2.5 A supply.

## 5. Active-antenna supply

- **Current limit and short protection:** TPS2553 (2.5–6.5 V; ILIM adjustable 75 mA–1.7 A;
  RILIM 210 kΩ gives 110/130/150 mA; 2 µs response; FAULT output; SOT-23-6, Active)
  https://www.ti.com/lit/ds/symlink/tps2553.pdf
  Feed it from 3V3 digital, or from 5 V with a jumper for 5 V antennas. MAX4995 is
  **unverified** (site unreachable). A resistor plus PNP limiter would work too, but the
  TPS2553 is cheap and reports the fault.
- **Detection:** put a 10 Ω shunt after the TPS2553 and read both ends with two RP2350 ADC
  channels through 2:1 dividers. Open is below about 3 mA. Normal is 5–40 mA (0.05–0.4 V
  across the shunt). Short is signalled by FAULT.
- **LC99T VDD_RF:** not checked here (unverified). Many modules pass VCC_RF through with no
  limit, so use the external bias-T with the TPS2553 whatever the module offers.
- **Bias-T for L1+L5 (1176–1610 MHz):**
  - RF choke: 0402 wirewound with self-resonance at or above about 2 GHz, about 27–39 nH
    (33 nH gives XL ≈ 244 Ω at 1176 MHz and 334 Ω at 1610 MHz). Check SRF and Q in the
    vendor's S-parameters (Murata LQW15AN series), unverified.
  - DC side: a 10 Ω series resistor, 100 pF + 1 µF to ground, then the TPS2553.
  - RF path to the module: DC-block 47–100 pF C0G 0402 (Xc ≈ 2.9 Ω at 1176 MHz for 47 pF).
    The module's own RF input may already be DC-blocked; check the module manual.

## 6. Temperature sensors

- **TMP117** (TI): ±0.1 °C max (−20..50 °C), ±0.15 °C (−40..70 °C); 16-bit (7.8 m°C).
  I2C 0x48/0x49/0x4A/0x4B by ADD0 to GND/V+/SDA/SCL. Active (TMP117AIDRVR WSON-6,
  TMP117AIYBGR DSBGA). https://www.ti.com/lit/ds/symlink/tmp117.pdf
  Three on the RP2350's I2C: **OCXO 0x48, TCXO 0x49, board/reference 0x4A**, which leaves
  0x4B spare. They do not clash with the Pi's ID EEPROM (0x50, on the ID_SD/ID_SC bus).
  Mount the OCXO sensor on the can's flank with thermal pad or epoxy, or on a copper island tied to it.
- Alternatives: TMP1075 (±1 °C max −40..110 °C, LM75-compatible; good enough for "board")
  https://www.ti.com/lit/ds/symlink/tmp1075.pdf. TMP119 / AS6221 / STS4x are around
  ±0.1–0.2 °C — unverified.

## Recommended BOM (summary)

| Role | Part | ~Price (unverified) | LCSC/JLC |
|---|---|---|---|
| Coarse + fine DAC | 2× DAC8830 | $12–17 ea | listed (C42816, C527455), low stock |
| Reference | REF7040QDGKR | $9–15 | not stocked at LCSC; Digi-Key/Mouser |
| Op-amps | OPA2387 + OPA387/OPA388 | $3–5 ea | OPA2387 listed (C2861203) |
| OCXO boost | TPS61022 (FPWM, 5.5 V) | ~$1 | check |
| OCXO LDO | TPS7A94 | ~$3–4 | not found at JLC; Digi-Key/Mouser |
| AVDD5 / 3V3A LDO | TPS7A20 (5.0 V and 3.3 V) | ~$0.3 | check |
| 3V3 digital | TLV75733P | ~$0.2 | check |
| RP2350 inductor | Abracon AOTA-B201610S3R3-101-T | ~$0.2 | check |
| Mux + limit | TPS2121 | ~$1.5 | check |
| ESD | TPD4E05U06 (+TPD1E10B06 on VBUS) or USBLC6-2SC6 | <$0.5 | USBLC6 basic part |
| CC | 2× 5.1 kΩ + RP2350 ADC (TUSB320 optional) | – | – |
| Antenna | TPS2553 + 33 nH 0402 WW + 47–100 pF C0G | ~$0.6 | check |
| Temperature | 3× TMP117 | ~$3 ea | check |

## Power budget

Assumptions: boost efficiency 90 %; boost output 5.5 V; boost input 4.75 V worst case.
The OCXO is 600 mA at start (datasheet max) and 250 mA steady. AVDD5 is about 12 mA:
REF7040 6.5 mA max, 2× DAC8830 about 2 mA including their reference loads, op-amps about
2 mA. The 3V3D figures are estimates (unverified): RP2350 about 40 mA, flash 15 mA, GNSS
module about 60 mA, antenna 40 mA typ and 150 mA limit. The 3V3A figure is an estimate:
TCXO plus clock about 30 mA.

| Rail | Load | Worst-case current | Source (Pi case) | Source (USB-C case) |
|---|---|---|---|---|
| OCXO 5.0 V (TPS7A94) | OCXO | 600 mA start / 250 mA steady | boost ← mux ← Pi 5 V | boost ← mux ← VBUS (only if CC ≥ 1.5 A) |
| AVDD5 5.0 V (TPS7A20) | REF7040, DACs, op-amps | 12 mA | boost 5.5 V | boost 5.5 V |
| Boost input (5.5 V × (I_OCXO + 12 mA) / 0.9 / 4.75 V) | – | **790 mA start / 330 mA steady** | Pi 5 V | VBUS |
| 3V3D (TLV757P) | RP2350, flash, GNSS, antenna | 265 mA (antenna at its limit) / 155 mA typ | mux 5 V (linear, same current) | VBUS |
| 3V3A (TPS7A20) | TCXO, clock, ADC ref | 40 mA | mux 5 V | VBUS |
| RP2350 1.1 V core | internal SMPS from 3V3D | (included in 3V3D) | – | – |
| **Total at 5 V input** | – | **≈1.10 A start, ≈0.53 A steady** (≈0.6 A with antenna at its limit) | Pi 5 V header (fine with a 3 A or larger PSU; marginal on Pi 3B with 2.5 A) | VBUS: needs a ≥1.5 A advertisement with the OCXO on; at default USB current only 3V3D+3V3A ≈ 0.2–0.3 A run, with the OCXO off |
