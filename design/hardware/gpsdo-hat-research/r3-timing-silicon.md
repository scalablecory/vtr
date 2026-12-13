# R3: timing silicon for the GPSDO HAT (research, 2026-12-12)

Context: CTI OSC5A2B02 10 MHz OCXO (5 V HCMOS, -80/-120/-140 dBc/Hz at 1/10/100 Hz),
RP2350 clocked from it, mostly 3.3 V, JLCPCB assembly. Datasheets downloaded and grepped
where reachable. **analog.com and mouser.com did not answer from this machine**, so every
Analog Devices figure below (AD9545/6, AD9910, AD9852, DS1023 detail) is from search
snippets or memory and marked "unverified". Prices are distributor snapshots from search
results (they disagree between snapshots; re-check before ordering).

## 1. Time-to-digital converters

| | TI TDC7200 | ScioSense AS6500 (TDC-GPX2, SPI) | ScioSense AS6501 |
|---|---|---|---|
| Channels | 1 start, up to 5 stops | 4 stops (or 2 combined), timestamps vs REFCLK | 2 stops (or 1 combined) |
| Resolution / single-shot | LSB 55 ps, std dev 35 ps | 20 ps rms typ (30 max); 15/10 ps rms in 2x/4x high-res | same core, 10 ps rms hi-res |
| Range | Mode 1: 12–500 ns; Mode 2: 250 ns–8 ms | "unlimited" 0–16 s (REFCLK index + fine) | same |
| Reference | CLOCK 1–16 MHz (8 MHz typ) | REFCLK 2–12.5 MHz, differential or CMOS single-ended → OCXO 10 MHz directly | same |
| Other | INL n/a | INL 20 ps max, DNL 5 ps, channel isolation 20/100 ps, offset 100 ps, offset drift 0.5 ps/K typ; peak 50 MSPS/stop, 20 ns pulse spacing, SPI readout ~1.5 MSPS total; 16-deep FIFO/ch | LVDS serial outputs only (needs FPGA) → reject for an MCU |
| Supply / pkg | 2–3.6 V, TSSOP-14 | 3.3 V + 1.8 V (on-chip LDO available), QFN40 6×6 | 3.3 V, QFP48 |
| Price / stock | LCSC C2653139 ~US$1.5–1.7, thousands in stock; Mouser ~$2.34 | Digi-Key ~US$26 (1), ~$20 (500), stock ~100–550; **LCSC C17394132 out of stock** (~$49 list); Future: 52+ wk factory lead | — |

Sources: TDC7200 https://www.ti.com/lit/ds/symlink/tdc7200.pdf ; AS6500
https://www.sciosense.com/wp-content/uploads/2023/12/AS6500-Datasheet.pdf (DS000640 v4-00,
table "Converter Characteristics") ; AS6501
https://www.sciosense.com/wp-content/uploads/2023/12/AS6501-Datasheet.pdf ; prices
https://www.lcsc.com/product-detail/C2653139.html ,
https://www.digikey.com.br/en/products/detail/sciosense/AS6500-FQFM/10324306 ,
https://lcsc.com/product-detail/Interface-Specialized_Sciosense-AS6500-FQFM_C17394132.html .
One LCSC snapshot flagged a TDC7200 listing "not recommended for new designs" (unverified;
TI's product page was not checked).

Newer parts: none found that beat AS6500 for an MCU (TDC7201 = dual TDC7200 in 25-ball
nFBGA, LCSC C2653152 — BGA, awkward for a 4-layer JLC board but possible).

**Single multi-channel part vs several TDC7200.** TDC7200 is a start/stop interval
meter: each event needs arming by the MCU, a gate so STOP is an OCXO edge ≥12 ns after
START, and PIO to supply the coarse cycle count. Eight channels = 8 CS + 8 INTB + gating
logic and 35 ps per shot. AS6500 is a true timestamping TDC referenced to the OCXO: every
stop edge on any of 4 inputs gets (REFCLK index, fine offset) with 20 ps rms, no arming,
and the 10 MHz OCXO is a legal REFCLK. A mux in front of one AS6500 would add a
channel-dependent, temperature-dependent delay and lose simultaneity; two AS6500s are
cleaner. Cost: ~$45–50 for 2× AS6500 vs ~$12 for 6–8× TDC7200 plus glue.

**Input conditioning (both TDCs):** 10 MHz-class inputs must be decimated before a stop
input (SPI throughput 1.5 MSPS total). Do not divide with PIO (resamples at 6.67 ns).
Use an "edge picker": PIO raises ARM; a 74LVC1G74 clocked *by the input itself* samples ARM
and passes exactly one input edge (timing = input edge + constant clk→Q). One 1G74 per
channel (~$0.05, LCSC basic parts). Or a 74LVC163/SN74LV8154 counter per input.

**Digital DMTD in PIO (for 10 MHz-class inputs).** An offset clock f_o = 10 MHz − 10 Hz
(a spare Si5341/Si5340 MultiSynth output, below) clocks one D-FF per input (74LVC74 /
74LVC1G80); each FF output is a 10 Hz beat note whose edge time is the input phase
magnified by f/Δf = 10⁶. Each offset-clock period advances the sampling phase by
100 ns × 10⁻⁶ = **0.1 ps**, which is the quantisation; PIO time-stamps beat transitions at
150 MHz (6.67 ns × 10⁻⁶ = 6.7 fs, not limiting). Real resolution is set by FF + input
jitter: with ~1–3 ps rms the beat edge "chatters" over 10–30 offset cycles, and a
first/last/median deglitch gives roughly **~1 ps per beat edge, 10 samples/s per channel**
(estimate, unverified; White Rabbit's DDMTD reaches sub-ps with ratio 2¹⁴, Moreira et
al., ISPCS 2010, unverified citation). Offset-clock noise is common mode when the OCXO
itself is one of the sampled channels. Limits: works only for inputs near f_o (or a
second offset clock per nominal frequency: e.g. 19.2 MHz − 10 Hz on another MultiSynth for
the TCXO); measures phase modulo 100 ns (use the TDC for the coarse part); GNSS CLK_OUT and
Pi GPCLK carry fractional-divider jitter (ns-level), which DMTD sees faithfully but which
then dominates.

**Recommended channel plan**
- AS6500 #1 (REFCLK = OCXO via fan-out): STOP1 GNSS PPS; STOP2 ensemble PPS read-back;
  STOP3 GNSS 10 MHz CLK_OUT via edge picker (e.g. 1 kHz); STOP4 TCXO via edge picker.
- AS6500 #2 (same REFCLK, separate CS): STOP1 Pi GPCLK via edge picker; STOP2 ensemble
  10 MHz via edge picker (self-check of the synth); STOP3 spare external PPS; STOP4 spare
  external 10 MHz via edge picker.
- DMTD block (6× FF, offset clock from the synth): OCXO, ensemble 10 MHz, GNSS 10 MHz,
  external 10 MHz (+ TCXO with its own offset clock). Gives ~ps phase at 10 Hz for the
  10 MHz-class comparisons; the AS6500 resolves the cycle ambiguity and covers PPS.
- Budget alternative if AS6500 stock fails at JLC: 6× TDC7200 (in stock on LCSC) with
  PIO coarse count + gating FFs; accept 35 ps/shot.

## 2. Ensemble 10 MHz synthesizer

| | Skyworks Si5341 / Si5340 (Rev D) | TI LMK05318B | Skyworks Si5345 / Si5395 | ADI AD9546 / AD9545 | DDS |
|---|---|---|---|---|---|
| Reference from OCXO | IN0–2 clock 10–750 MHz (min 10 MHz since rev 1.1) or XAXB; PLL BW **1.0 MHz** typ, so close-in = OCXO | XO input 10–100 MHz takes the OCXO; also feed OCXO to PRIREF (DCO acts on the DPLL, which needs a reference); DPLL BW 0.01 Hz–4 kHz, APLL1 BW 100 Hz–10 kHz | needs 48–54 MHz crystal (XAXB); OCXO on IN (8 kHz–750 MHz); DSPLL BW 0.1 Hz–4 kHz → set ~kHz so OCXO dominates close-in | 52 MHz crystal system clock (ADI eval board); OCXO as DPLL reference; reference TDC max 200 kHz (eval guide) | — |
| Frequency step | MultiSynth FINC/FDEC, 44-bit step word, "as low as 0.001 ppb" (1e-12) on each of 5 (4) N dividers | DCO "< 1 ppt per step" (< 0.001 ppb) | DCO 0.001 ppb | very fine (aux NCO < 1.37 pHz; DPLL tuning unverified) | AD9910: 32-bit FTW @1 GHz = 0.23 Hz (2.3e-8) ✗; AD9834/AD9837: 28-bit @75/16 MHz ✗ (and 16 MHz clock cannot make 10 MHz); AD9852/AD9854: 48-bit @300 MHz = 1.07 µHz (1e-13) (unverified) |
| Phase step | by integrating a DCO offset for a timed interval (1e-12 × 0.1 s = 0.1 fs granularity); zero-delay mode | same + DPLL phase-cancellation | same | explicit phase offset ~fs resolution (snippet "3.55 fs, 2⁻⁴⁸ s", unverified) | 14-bit phase offset (100 ns/16384 = 6 ps) |
| Close-in noise 1/10/100 Hz | not published below 100 Hz; follows OCXO inside the 1 MHz BW (in-band PLL floor estimate ≈ −160 dBc/Hz at 10 MHz, unverified) | not published at these offsets; follows XO/REF within APLL/DPLL BW | not published; follows input within DSPLL BW | not published (unverified) | DDS residual typically very low but 1e-12 steps need 48-bit FTW |
| Supplies | VDD 1.8 V + VDDA 3.3 V + VDDO 1.8/2.5/3.3 V; Si5340 680 mW typ | **3.3 V core only** + 1.8/2.5/3.3 V VDDO; ~306 mA core in TI's example (~1 W) | 1.8 V + 3.3 V | 1.8 V (+3.3 V IO via LDO on eval) | 1.8 + 3.3 V, ~1 W (unverified) |
| NVM / boot | 2× OTP NVM; else load over I²C/SPI from RP2350 | on-chip EEPROM (100 cycles) | OTP | no usable config EEPROM on eval board; host loads | host |
| Package | Si5341 64-QFN 9×9; Si5340 44-QFN 7×7 | 48-VQFN 7×7 | 64-QFN 9×9 | 48-LFCSP 7×7 (unverified) | 100-TQFP / 80-LQFP |
| Price / stock | Si5340B-D-GM Digi-Key ~$21 (1), LCSC C3607873 ~$25, 49 pcs; Si5341B-D-GM Digi-Key ~3000 pcs | LCSC C3611586 ~$13.5–17, 19–53 pcs; JLC part C3611029 (RGZT) | ~$30 (unverified) | ~$40–60 (unverified) | AD9852 ~$60–90 (unverified) |

Sources: Si5341/40 https://www.skyworksinc.com/-/media/Skyworks/SL/documents/public/data-sheets/si5341-40-d-datasheet.pdf
(Tables 5.3, 5.8; section 3.5.13 DCO) ; Si5345
https://www.skyworksinc.com/-/media/Skyworks/SL/documents/public/data-sheets/si5345-44-42-d-datasheet.pdf ;
LMK05318B https://www.ti.com/lit/ds/symlink/lmk05318b.pdf (XO input table, §8.2.2–8.2.3, DCO
§) ; AD9546 eval guide https://wiki.analog.com/resources/eval/ad9546-user-guide ; prices
https://www.lcsc.com/product-image/C3607873.html , https://www.lcsc.com/product-detail/C3611586.html ,
https://www.digikey.com/en/products/detail/skyworks-solutions-inc/SI5341B-D15657-GM/21800238 .

Notes: in every DPLL/PLL option the close-in noise of the 10 MHz output is the OCXO's only
while the OCXO is inside the loop bandwidth: run wide loops (Si5341 1 MHz fixed; LMK05318B
APLL1 ≥1 kHz; Si5345 4 kHz). Do not let the output free-run on a crystal (AD9546 system
clock, Si5345 XAXB, LMK05318B in holdover follows the XO = OCXO, which is fine). Output
dividers from multi-GHz VCOs give 10 MHz cleanly; LVCMOS outputs up to 250 MHz.

**Recommendation: Si5340 (or Si5341 if ≥5 independent frequencies are wanted).** Reasons:
plain clock generator with OCXO as the PLL reference and a 1 MHz loop, so close-in noise is
the OCXO's with no crystal and no DPLL state machine; FINC/FDEC on each MultiSynth gives
1e-12 steps per output independently — one MultiSynth for the ensemble 10 MHz, one for the
ensemble-PPS timing clock (section 3), one for the DMTD offset clock (10 MHz − 10 Hz), one
for a TCXO-frequency offset clock; configuration loaded by the RP2350 over I²C (no OTP
burn needed). Costs: 1.8 V rail, ~0.7 W, QFN-44 on JLC (in stock at LCSC in small qty).
Runner-up **LMK05318B**: single 3.3 V core, on-chip EEPROM, cheaper, but its DCO steers
the single DPLL domain only (one steerable domain; APLL2 domain unrelated), ~1 W. AD9546
is the most capable (explicit fs phase offsets) but needs a 52 MHz crystal, 1.8 V, a large
register map and could not be verified here. DDS: only 48-bit parts (AD9852/54, old,
expensive, ~1 W) meet 1e-12; reject.

## 3. Programmable delay for the ensemble PPS

| Part | Step / bits | Span | Supply / levels | Pkg | Status / stock |
|---|---|---|---|---|---|
| onsemi MC100EP195B | ~10 ps (11 ps typ in parametric), 10 bits + cascade bit | 2.2–12.2 ns (10.2 ns net) | 3.3 V LVPECL/ECL | 32-LQFP / 32-QFN | Active (onsemi, Digi-Key) |
| Microchip SY89295U | 10 ps, 10 bits + cascade | 3.2–14.8 ns | 2.375–3.6 V, LVPECL | 32-MLF / TQFP | Active/Production (Arrow, Octopart) |
| onsemi NB6L295 | 11 ps, 511 steps, dual channel | 3.2–8.8 ns per ch; 0–11 ns extended mode | 2.375–3.6 V, LVPECL out (NB6L295M = CML) | 24-QFN 4×4 | **LCSC C464032** |
| ADI/Maxim DS1023-25 | 0.25 ns, 8 bits | 63.75 ns | 5 V, CMOS/TTL | SOIC-16 | Production (ADI page); too coarse for tens of ps |

Sources: https://www.digikey.com/en/products/detail/on-semiconductor/MC100EP195FAG/13467319 ,
https://www.onsemi.com/products/timing-logic-memory/clock-data-distribution/skew-management/mc100ep195b ,
https://www.digikey.ca/en/products/detail/microchip-technology/SY89295UTG-TR/1617864 ,
https://www.onsemi.com/pdf/datasheet/nb6l295-d.pdf , https://www.lcsc.com/product-detail/C464032.html ,
https://www.analog.com/en/products/ds1023.html (search snippet; site unreachable here).
ECL datasheets were not downloadable (onsemi/Microchip returned HTML); figures are from
distributor listings and search snippets.

**Recommendation: no delay line; trim by synthesizer phase.** Derive the ensemble PPS
from a dedicated Si5340 MultiSynth output (10 MHz or 100 MHz "PPS clock"): PIO raises a
PPS-enable once per second, a 74LVC1G74 clocked by that synth output re-times it, so the
PPS edge = synth edge + constant clk→Q. Coarse trim = which cycle PIO picks (100 ns or
10 ns steps), fine trim = DCO phase slew of that MultiSynth (any amount over the full
cycle, fs granularity, phase-continuous), independent of the ensemble 10 MHz output. No
level translation, no ECL power.
Fallback (if an independent delay is wanted after the re-timing FF): PIO/FF coarse +
**NB6L295 in extended mode** (0–11 ns > 6.67 ns or 10 ns coarse step; on LCSC). Level
translation: LVCMOS → LVPECL input via AC-coupling + bias network (or DC Thevenin
divider), LVPECL output → LVCMOS with an ECL-to-TTL translator (onsemi MC100EPT25, or an
LVDS/LVPECL receiver such as SN65LVDS2; part numbers unverified for availability) — each
adds its own delay tempco (calibrate in-loop via the PPS read-back TDC channel).

## 4. Fan-out, level shift and output drivers

- **5 V → 3.3 V at the OCXO:** SN74LVC1G125 (or 1G34) on 3.3 V; inputs accept 5.5 V,
  ±24 mA at 3.3 V. https://www.ti.com/lit/ds/symlink/sn74lvc1g125.pdf . Place at the
  OCXO pin; it also isolates the OCXO from the fan-out load.
- **Fan-out:** TI **LMK1C1104** (1:4, TSSOP-8) / **LMK1C1106/1108** (1:6/1:8, TSSOP-14/16):
  3.3/2.5/1.8 V, f_max 250 MHz, additive jitter 7.5 fs typ (1104) / 12 fs (110x), skew
  <50 ps, R_OUT 50 Ω typ, input 3.3 V tolerant only (hence the 1G125 first), synchronous
  global output enable 1G (no runt pulses). LCSC C1855734 (1104) ~$1.0–1.4, C2859546
  (1102) ~$1.0, thousands in stock. https://www.ti.com/lit/ds/symlink/lmk1c1104.pdf ,
  https://www.ti.com/lit/ds/symlink/lmk1c1106.pdf . Additive jitter is specified 12 kHz–20
  MHz; close-in (1–100 Hz) flicker of LVCMOS buffers is not published (unverified that it
  stays below the OCXO's −120 dBc/Hz at 10 Hz; measure).
  Alternatives not downloaded: Skyworks Si53302/Si53306 (universal-input differential
  buffers, overkill), Renesas 5PB1104 (1:4 LVCMOS, unverified).
  Suggested tree: OCXO → 1G125 → LMK1C1106: RP2350 XIN, AS6500 #1 REFCLK, AS6500 #2
  REFCLK, Si5340 IN0, DMTD reference FF, OCXO-SMA driver. Keep header and SMA drivers
  on separate buffer outputs so cable loads do not modulate the TDC reference.
- **Header 10 MHz gating:** a separate LMK1C1102 whose synchronous 1G is driven by a GPIO
  (glitch-free enable), series 33 Ω.
- **10 MHz SMA, sine:** 2–3 paralleled SN74LVC1G125 (each with its own series resistor,
  total source ≈ 50 Ω) driving a 50 Ω 5th–7th-order low-pass (fc ≈ 13–15 MHz). A 3.3 V
  square with 50 Ω back-termination gives 1.65 Vpp at the load; its fundamental is
  (4/π)·0.825 V = 1.05 V peak → **≈ +10 dBm** before filter loss (computed), within the
  usual +7…+13 dBm reference-input window. Harmonics: 3rd at −9.5 dBc before filtering;
  need ≥35 dB at 30 MHz. Option: 1:1 RF transformer for ground isolation from the Pi.
  A CMOS-square SMA variant is the same driver without the filter (1.65 Vpp into 50 Ω).
- **PPS SMA:** "TTL into 50 Ω" wants ≥2.4 V at the load, impossible from 3.3 V with back
  termination. Use 5 V drivers with TTL-threshold inputs: **74ACT244/74ACT541** (4
  sections paralleled, each ~200 Ω series ⇒ 50 Ω) or 2× **SN74LVC1T45** (3.3 → 5 V
  translator, ±32 mA at 5 V) paralleled ⇒ ~2.5 V into 50 Ω with back termination, ~5 V
  into high-Z. Plain 74AC244 at 5 V does **not** accept 3.3 V inputs (V_IH = 0.7·V_CC =
  3.5 V; same for LVC1G125 at 5 V, see its datasheet). Use a filtered 5 V from the Pi rail.

## 5. TCXO (18–26 MHz, low short-term ADEV, low hysteresis)

| Part | Freq | Stability / slope | Hysteresis | ADEV | Phase noise (10 MHz carrier) | Price / stock |
|---|---|---|---|---|---|---|
| SiTime **SiT5501** (Elite X, Stratum 3E) | 1–60 MHz, 1 Hz steps | ±10 ppb (−40…105 °C); slope ±0.3 typ / ±0.5 max ppb/°C | ±0.8 typ / ±2 max ppb | 1.5e-11 @10 s | −80 / −109 / −130 / −145 dBc/Hz @1/10/100/1k Hz | unverified (likely ≥$100) |
| SiTime SiT5503 | 1–60 MHz | ±5 ppb, ±0.3 ppb/°C; holdover feature | unverified | 2e-11 @10 s (regional page) | unverified | unverified |
| SiTime **SiT5356** | 1–60 MHz | ±100–250 ppb; slope ±0.9 typ / ±2 max ppb/°C | ±25 typ / ±42 max ppb | 1.5e-11 @10 s | −80 / −108 / −127 / −148 dBc/Hz | LCSC ~$129 (1) / ~$51 (200), 19.2 MHz variants listed (often out of stock); Digi-Key varies |
| SiTime SiT5358 (DCTCXO, I²C pull) | 1–60 MHz | ±50 ppb, ±1 ppb/°C | — | 3e-11 @10 s (product page) | — | — |
| SiTime SiT5155 | 12 std freqs | ±0.5 ppm, ±15 ppb/°C | — | 3e-11 @10 s (product page) | — | — |
| Rakon **RTN5032A** (Niku, Stratum 3) | 10–160 MHz; std 19.2, 19.44, 20, 38.4 … | ±100 ppb (−40…85), slope ±20 ppb/°C | ±50 ppb (optional spec) | 3e-11 @0.1 s, **4e-11 @1 s**, 8e-11 @10 s | −125 dBc/Hz @100 Hz (38.88 MHz) | unverified |
| Rakon CFPT9300 | 20 MHz option | — | — | 5e-11 @1 s (snippet) | — | unverified |
| Epson TG7050CKN / TG5032CGN / TG-5511CA | 10–40 MHz | TG-5510CA ±0.28 ppm | — | Epson ATIS slide: 2.8e-11 / 1.7e-10 / 2.8e-10 (metric unnamed, unverified) | — | LCSC lists TG-5510CA |
| Connor-Winfield TB series | 10–100 MHz | — | — | 1.0e-10 @1 s max | — | unverified |

Sources: SiT5501 https://www.sitime.com/datasheet/SiT5501 (Table 1, Table 4) ; SiT5356
https://www.sitime.com/datasheet/SiT5356 (Rev 1.08, Tables 1, 4) ; SiT5358/5155/5356
product pages https://www.sitime.com/products/super-tcxos/sit5358 (and /sit5155, /sit5356;
note: these pages say datasheets and samples remain on Renesas.com through late 2026 and
new designs go via SiTime sales) ; SiT5503
https://www.sitime.com/ja-jp/products/chaoandingmhzsuper-tcxo/super-tcxos/sit5503 ; RTN5032A
https://www.rakon.com/hubfs/Files/Product%20datasheets/TCXO/TCXO%20RTN5032A.pdf ; CFPT9300
https://www.rakon.com/hubfs/Files/Product%20datasheets/TCXO/TCXO%20CFPT9300.pdf ; Epson
https://tam.atis.org/wp-content/uploads/2021/03/Presentation-Epson-1.pdf ; SiT5356 prices
https://www.lcsc.com/product-detail/C1009849.html . SiTime ADEV is "measured 2 hours after
start-up in a chamber at constant temperature, still air" (SiT5501 note 5).

**Recommendation: SiT5501 at 19.2 or 25 MHz** if the price is acceptable: hysteresis
±0.8 ppb and slope ±0.3 ppb/°C are an order of magnitude better than SiT5356, close-in
phase noise equals the OCXO at 1 Hz, and any frequency 1–60 MHz is orderable (pick 19.2 MHz
or 24/25 MHz to avoid 10 MHz harmonics with the OCXO). Budget choice: SiT5356 (same
ADEV/phase noise, but ±25 ppb hysteresis). Rakon RTN5032A if a quartz part is preferred
(published 1 s ADEV 4e-11). A 10 MHz TCXO is not clearly better on any datasheet figure; no
reason to choose it. All SiTime 5032 Super-TCXOs are 10-pin ceramic 5.0×3.2 mm, 2.25–3.63 V.

## Summary of recommendations

1. TDC: 2× AS6500 on the OCXO as REFCLK (8 timestamped channels, 20 ps rms), edge-picker
   FFs for 10 MHz-class inputs; add the FF-based DMTD (offset clock from the synth) for ~ps
   10 MHz comparisons. Fallback for JLC stock: TDC7200 per channel.
2. Synth: Si5340 (Si5341 for 5 MultiSynths), OCXO on IN0, FINC/FDEC 1e-12 steps per
   output. Runner-up LMK05318B (3.3 V only, EEPROM, one steerable domain).
3. PPS trim: re-time the PPS on its own synth output and trim with DCO phase slews; no
   delay line. Fallback NB6L295 (LCSC) with LVPECL translation.
4. Buffers: SN74LVC1G125 at the OCXO pin → LMK1C1106/1108; LMK1C1102 with sync enable for
   the header; paralleled LVC1G125 + LPF for +10 dBm sine; 74ACT244 or SN74LVC1T45 at 5 V
   for the PPS SMA.
5. TCXO: SiT5501 (19.2 or 25 MHz); SiT5356 on a budget; Rakon RTN5032A for quartz.
