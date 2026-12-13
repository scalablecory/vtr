# R1: Quectel LC99T (IA) for the GPSDO HAT

Research date 2026-12-12. Every fact carries a source tag; the tags are listed at the end.
"Not found" means no primary source was reached; "unverified" marks inference.
The gated Quectel documents (Firmware Upgrade Guide V1.6, Protocol Specification V1.2, Hardware
Design V1.2, Reference Design V1.1, Hardware Difference Introduction) need a Quectel login and were
**not** obtained. Public copies used: Hardware Design **V1.0** [HD] and Protocol Specification **V1.0**
(2023-02-09) [PS]. Newer firmware may differ.

## 1. Chip inside and timing firmware

- Chipset: **ST Teseo V** for both LC99T and LC29T (Quectel GNSS product overview V4.4, timing
  table "Chipset: TESEO V") [OV]. The exact part (STA8100GA vs STA8135GA) is not stated anywhere
  found. HD's block diagram lists "a GNSS IC, an RF front-end IC, two additional LNAs, two SAW, a
  coupler, a flash memory, a TCXO and an XTAL" [HD §2], and Table 12 lists junction limits for
  "GNSS IC, MCU, Flash" [HD §5.5]. STA8100GA is the Teseo V dual-band L1/L5 chip, Cortex-M7 up to
  314 MHz, 26 MHz TCXO, fractional PLL, PPS_OUT, and an alternate-function CLKOUT pin [ST8100].
  Unverified: which Teseo V part, and whether the "RF front-end IC" is STA5635A.
- Firmware name format: `LC99TIANR01A01V02` (reply to `$PSTMGETPAR,1,63`) [PS §5.1].
- Timing features in the firmware [PS §2.3.7–2.3.14]: PPS manager (`$PSTMPPS`), Position Hold
  (fixed position), Auto Position Hold (survey-in by sample count), T-RAIM with alarm threshold,
  per-constellation RF delay, mixed-constellation time correction, `$PSTMPPSDATA`,
  `$PSTMPOSHOLD`, `$PSTMTRAIMSTATUS/USED/RES/REMOVED`, `$PSTMUTC`. Datasheet also claims
  "single-satellite timing" [DS11]. OSNMA: an application note exists (gated) [PP].
- Power: VCC 290 mA acquisition / 285 mA tracking (~0.95 W) [HD Table 15]. HD: "a heatsink must
  be added. Otherwise, the internal chip may work abnormally due the high temperature" [HD §5.5].

## 2. Per-pulse quantization error (sawtooth)

- **Reported: yes**, in `$PSTMPPSDATA` field 25 `<QuantizationError>`, unit **seconds**,
  scientific notation (example `5.191e-09`) [PS §2.3.8]. Same field in ST's own Teseo III and
  Teseo VI manuals ("Quantization error [s]", "Double (scientific notation format)") [UM2399
  §12.6.64; UM3407].
- Full field list (Teseo V/Quectel order): OnOff, PPS_Valid, SyncValid, OutMode, RefTime,
  RefConst, PulseDuration, PulseDelay, GPS/GLONASS/BDS/Galileo RF delay, InvertedPolarity,
  FixCond, SatTh, ElevMask, ConstMask, **RefSec**, FixStatus, UsedSats, GPS_UTC_DeltaS,
  GPS_UTC_DeltaNs, GLONASS_UTC_DeltaNs, GalileoUTC_DeltaNs, **QuantizationError**,
  **PPS_ClockFreq** (Hz), TcxoClockFreq (Hz), BDS_UTC_DeltaTime_S [PS §2.3.8].
- PPS timer clock: example `PPS_ClockFreq = 65473971.84` Hz, `TcxoClockFreq = 26000005.36` Hz
  [PS §2.3.8]. 65.47 MHz = 64 × f0 (1.023 MHz) corrected for TCXO error; `$PSTMTG` describes
  `<PPS_Edge>` as "PPS edge counter @ 64F0 resolution" [PS §2.3.16]. So the PPS edge grid is
  ~15.27 ns (inference from these numbers). ST Teseo III CDB-197: "For accurate timing
  application 64MHz is mandatory" [UM2399 §13.30].
- Range seen in the field: users report values **0 to ~16 ns** (always positive) on L26-T
  (Teseo III) [QF48719]; another log shows 1.128e-08 and 8.651e-09 [QF55938]. Consistent with a
  one-sided 0..1 tick error (inference). A Quectel support engineer (Raphael-Q, Support-team)
  confirmed the 26 MHz value is the TCXO, not the PPS clock, but did not answer how to apply the
  error [QF48719].
- **Which pulse it applies to: not documented.** PS defines `<RefSec>` as "Second to which the
  reported PPS data is applied" [PS §2.3.8]; ST UM2399 says "Second at which the reported PPS
  data is applied" [UM2399]. ST staff (F. Virlinzi): "The UTC time information reported in the
  $PSTMUTC NMEA message are used to evaluates the Next PPS signal. The $PSTMPPSDATA reports
  against which UTC time the PPS has been evaluated/generated." The question "should the
  quantization error be added to the next PPS?" was **not** answered [STC]. Sign convention: not
  found. Known issue: RefSec occasionally skips a second (message missing) on L26-T, unanswered
  by Quectel as of 2026-04 [QF55938].
- Output must be enabled: `$PSTMSETPAR,32,3,0,1,0x200000*4E` then `$PSTMSAVEPAR*58`, then
  restart [PS §2.3.8 note 7].

## 3. Timing mode, T-RAIM, PPS configuration, timescale, leap seconds

Command form `$PSTMPPS,<1=get|2=set>,<CmdType>,...`; OK reply `$PSTMPPSOK,2,<CmdType>`, error
`$PSTMPPSERROR` [PS §2.3.7]. PS says of `$PSTMPPS`: "Configurations are not saved after
resetting" [PS §2.3.7]; whether `$PSTMSAVEPAR` persists them is not stated (unverified).

| What | Command | Notes [PS §2.3.7.x] |
|---|---|---|
| PPS on/off | `$PSTMPPS,2,1,<0/1>` | |
| Output mode | `2,2,<0 every s / 1 even / 2 odd>` | |
| Timescale | `2,19,<RefTime>` | 0 UTC, 1 GPS, 2 GLONASS, 3 UTC(SU), 4 GPS-from-GLO, 5 BDS, 6 UTC(NTSC), 7 Galileo, 8 UTC(GST), 9 GPS-from-Galileo |
| Cable delay | `2,4,<ns>` | "compensate any delay on the PPS signal caused by cables and/or RF chain" |
| Per-constellation RF delay | `2,20,<SatType>,<ns>` | 0 GPS, 1 GLO, 3 GAL, 7 BDS; example values 350/305/357/841 ns |
| Pulse width | `2,5,<seconds>` | e.g. 0.5 |
| Polarity | `2,6,<0/1>` | 1 = inverted |
| All pulse data | `2,7,<mode>,<reftime>,<delay>,<width>,<pol>` | |
| PPS only when fixed | `2,8,<0/1 no fix, 2 2D, 3 3D>` | gate generation on fix |
| Min sats for PPS | `2,9,<n>` | |
| Timing elevation mask | `2,10,<deg>` | |
| Timing constellation mask | `2,11,<mask>` | bits 0 GPS,1 GLO,2 QZSS,3 GAL,7 BDS,11 GPS L5,12 E5a,14 B2a; QZSS/NavIC L5 not used |
| Fixed position (hold) | `2,13,<1>,<ddmm.mmmmmm>,N,<dddmm.mmmmmm>,E,<H_msl>` | |
| Survey-in | `2,14,<samples>` | 0 disables; restarts averaging; progress in `$PSTMPOSHOLD` |
| T-RAIM | `2,15,<0/1>,<alarm s>` | e.g. `1.5E-8`; sats above threshold removed; alarm raised |

- Get commands: `1,7` pulse data, `1,12` timing data, `1,13` position hold, `1,15..18` T-RAIM
  status/used/residuals (ns)/removed [PS §2.3.7.1–7].
- Status outputs: `$PSTMPPSDATA` (PPS_Valid, SyncValid, FixStatus, UsedSats),
  `$PSTMTRAIMSTATUS,<en>,<under/over alarm/unknown>,<alarm ns>,<ave error ns>,<used>,<removed>,
  <RefSecond>`, `$PSTMPOSHOLD` (each enabled via `$PSTMSETPAR,32,3,...` + SAVEPAR + restart)
  [PS §2.3.8–2.3.13].
- Leap seconds: current offset only — `$PSTMUTC,...,<GPS_UTC_Leap>,<validity 0 invalid/1 from
  NVM/2 valid>` [PS §2.3.14]; `GPS_UTC_DeltaS` in `$PSTMPPSDATA`; `<LeapSec>` in `$PSTMTG`
  (0 unknown, -1 invalid) [PS §2.3.16]. **Pending leap-second announcement (WNlsf/DN/ΔtLSF):
  not found** in any message. `$PSTMUTC` "used to evaluate the next PPS" [STC].

## 4. CLK_OUT 10 MHz

- Pin 23 CLK_OUT, DO, "Time pulse signal / Clock source output", CMOS at VCC levels
  (VOL ≤ 0.4 V, VOH ≥ VCC−0.4 V) [HD Table 6]. "generates 10 million pulses per second ...
  Maintaining high accuracy of CLK_OUT requires visible satellites in an open sky environment and
  a powered VCC" [HD §4.1.2]. Accuracy "10 MHz ±0.05 ppm" [HD Table 3; DS11]. The LC29T EVB brings
  it to an SMA [EVB29; QF33260].
- How it is generated: **not found.** The phrase about needing satellites implies it is
  corrected/steered by the GNSS solution, not a raw TCXO divide (inference). The module has a
  26 MHz TCXO and no OCXO [HD §2; PS PSTMTG example]; Teseo V has a fractional PLL and a CLKOUT
  alternate function [ST8100]. 10 MHz is not an integer divisor of 26 MHz or 65.47 MHz, so it is
  likely synthesized (fractional/NCO, cycle-to-cycle jitter expected) — unverified.
- Jitter / phase noise / duty cycle: **not found**. Phase coherence with 1PPS: **not found**.
  Configurable frequency: **not found** (no command in PS V1.0). ST said of Teseo-LIV4F that the
  PPS is 1 Hz only and "we have chipsets that can output a higher frequency clock" [STC4F].

## 5. Firmware upgrade over UART

- HD: upgrade transfers "a binary file image to the receiver and storing it in the non-volatile
  flash"; "highly important to implement a firmware upgrade mechanism in your system"; details in
  document [2] [HD §1.8].
- Guide: `Quectel_LG69T(AA,AD,AF,AI,AJ,AR)&LC29T(AA)&LC99T(IA)_Firmware_Upgrade_Guide_V1.6`
  (423 KB, 2024-07-10), **Registered Users only** [PP; FWDL]. **Not obtained**; framing, step
  list, recovery and NVM behaviour of the Quectel procedure are therefore not confirmed.
  Search snippets mention a recovery mode and RTCM-format upgrade in V1.6 (unverified).
- Entry: hold BOOT high ~50 ms from (≥0 ms before) VCC rise, then **float** it [HD Fig. 14].
  EVBs: hold BOOT button while powering on [EVB29; LG69EVB §6].
- Tools: Windows **QGNSS** ("Tools → Firmware Download") or **GNSSFlashTool**, option
  "LG69TAA_Download", image like `LG69TAANR01A01V01_..._BOOT.bin`, baud 115200 selectable, tools
  from Quectel download zone or support [LG69EVB §6; MLIB]. Linux/open tool: **not found**.
  QDownloadProj_Linux (forum upload) is for cellular modules (title only checked).
- Teseo V generic loader: ST Teseo-Suite "T5 X-Loader" (Windows, licensed), loader baud 115200,
  memory SQI, options "Erase NVM" and "Restore default product" (both erase settings), "GPIO
  Reset" on DTR/RTS for recovery [ACE]. So NVM survival is a loader option, not guaranteed
  (Quectel's default: not found).
- For reference only, **Teseo III** (not V) documented protocol [UM2399 §2.3]: host sends
  `0xBCD501F4` repeatedly until device sends `0x83984073` (3 s timeout); host sends `0xA3`, then
  an ImageOptions struct {eraseNVM, programOnly, chunk_size, baudRate, firmwareSize,
  CRC32, nvmAddressOffset, nvmSize}; chunks of 1–16 KB each ACKed `0xCC` (NAK `0xDD`); CRC check
  then reset. Whether Teseo V's boot ROM uses this: unverified (ST names a separate T5 loader).

## 6. UART, messages, raw data, NVM

- UART: one port, 115200/230400/460800/921600, no flow control [HD §4.1.1.1]. **Default:
  460800 bps** per datasheet V1.0/V1.1 [DS10; DS11]; LC29T EVB says 115200 [EVB29]; HD: "default
  settings may vary depending on software version". Change: `$PSTMSETPAR,1,15,0,0,<0xA..0xD>`
  + `$PSTMSAVEPAR*58` + restart [PS §5.2].
- Messages: NMEA 0183 V4.11 RMC, GGA, GSV, GSA, VTG, GLL, ZDA; PSTM proprietary [PS §2]. 1 Hz
  default, up to 10 Hz [HD Table 3]. Version query `$PSTMGETPAR,1,63*3B` [PS §5.1].
- Raw measurements: `$PSTMTS` per satellite — pseudorange (m), Doppler offset, carrier phase
  (cycles), flags (cycle slip, half-cycle, band, spoofing), C/N0; `$PSTMTG` epoch — WN, TOW,
  clock drift (NCO, Hz), clock bias (m), leap seconds, PPS edge counter, master time base
  [PS §2.3.16–17]. **RTCM output: not found.** Enable via `$PSTMSETPAR,32,4,0,1,0x100/0x200`.
- NVM: `$PSTMSAVEPAR` (`$PSTMSAVEPAROK/ERROR`), `$PSTMRESTOREPAR` (factory, needs reboot)
  [PS §2.3.5–6]. `$PSTMSETPAR` is used but not documented ("contact Quectel") [PS].
- Restarts: `$PSTMCOLD/WARM/HOT/SRR` [PS §2.3.1–4].

## 7. Reference circuit / BOM items

- VCC 3.0–3.6 V, ripple < 50 mV, rise < 50 ms; I 290 mA typ / 300 mA peak; LDO with high PSRR
  and fast discharge, **DC-DC not recommended**; TVS + 10 µF + 100 nF + 33 pF [HD §3.2.1,
  Table 15]. MCU control of VCC recommended for recovery [HD §3.2.1 note].
- V_BCKP 2.1–3.6 V, 280 µA (312 peak) while running, 55 µA (83 peak) backup; must come up with
  or before VCC; TVS + 4.7 µF + 100 nF + 33 pF [HD §3.2.2, Table 15]. Backup mode: VCC off ≥ 1 s,
  V_BCKP on. Power-on restart after brown-out: both rails < 100 mV for ≥ 1 s [HD §3.3–3.5].
- RESET_N: internal 10 kΩ pull-up **to V_BCKP**, "no external pull-up ... allowed", OC driver,
  low ≥ 100 ms [HD §4.2.1].
- BOOT: internal pull-down; **in normal mode the pin is driven/toggled by the module** (goes high
  ~8 ms after VCC and shows pulses from ~1.6 s) [HD Fig. 13].
- I/O at VCC level; no external voltage on I/O when module is off (pull-downs or 74LVC2G126
  buffer) [HD §4.3]. Level shifter if needed: SN74AXC2T245-Q1 [HD §4.1.1.1].
- Antenna: active L1+L5, total gain 10–20 dB, NF < 2.5 dB, out-of-band rejection > 30 dB,
  antenna must have **SAW before its LNA** [HD §5.1–5.2; DS11]. External SAW circuit near RF_IN
  "must be added", suggested RF360 B39162B2651P810; series 100 pF DC block, ESD diode ≤ 0.6 pF,
  bias via ≥ 68 nH inductor + 10 Ω (R2) + 100 pF/100 nF from VDD_RF [HD §5.2.1].
- VDD_RF = VCC (3.0–3.6 V), max 110 mA [HD Table 14]. With detection: ANT_ON (out) switches a
  MOSFET, ANT_DET/ANT_SHORT inputs from an external comparator, 22 Ω sense (R3 mandatory); logic
  SHORT=1,DET=1 normal; DET=0 open; SHORT=0 short (ANT_ON cut); after a short the module "must be
  reset manually" [HD §5.2.2, Table 10].
- Heatsink with TIM on the shield is mandatory [HD §5.5].

## Implications for the HAT

1. **Sawtooth correction is possible**: parse `$PSTMPPSDATA` (enable it and save to NVM), read
   `QuantizationError` (s, 0..~15 ns on a ~65.47 MHz grid). Which pulse it belongs to and its sign
   are undocumented: determine empirically on the bench by timestamping 1PPS on the RP2350 against
   the OCXO and checking whether subtracting the value from the previous or next edge lowers
   jitter. Match messages by `RefSec`, and tolerate missing seconds.
2. **Use 1PPS, not CLK_OUT, as the discipline reference.** CLK_OUT is ±0.05 ppm, TCXO-derived,
   with no published jitter or PPS coherence; at most a coarse or holdover-free sanity input.
3. **RESET_N**: drive with an open-drain GPIO (or NPN/NMOS), never push high, no pull-up; hold
   ≥ 100 ms low. **BOOT**: the module drives this pin in normal operation, so the RP2350 must keep
   it high-impedance except during update entry: drive high (through ~1 kΩ series) before/at
   VCC-on or RESET release, hold ≥ 50 ms, then release to input. Unverified whether RESET_N
   release (instead of VCC rise) also samples BOOT; give the RP2350 a load switch on the module's
   LDO enable so it can power-cycle (also the documented recovery from abnormal states).
4. **Update bridge**: the Teseo V loader protocol is not public and Quectel's tool is Windows
   only. The robust design is a transparent byte bridge (Pi UART or RP2350 USB-CDC ↔ module UART,
   baud set by the host, no parsing, DTR/RTS or a command mapped to BOOT/RESET/power sequencing)
   so QGNSS/GNSSFlashTool on a PC — or a future own tool — talks to the boot ROM. Expect NVM may
   be erased by the loader: firmware should re-apply its configuration after detecting a new
   version (`$PSTMGETPAR,1,63`). Obtain the Firmware Upgrade Guide V1.6 (login or
   support@quectel.com) before freezing this.
5. **Configuration at boot**: don't rely on defaults (baud 460800 vs 115200 conflicts); autobaud
   across the four rates, then set PPS reference time (GPS or UTC), cable delay, fix gating,
   T-RAIM, survey-in/position hold, and enable PPSDATA/TRAIMSTATUS/POSHOLD/UTC.
6. **Power/thermal**: ~1 W from 3.3 V via a dedicated low-noise LDO (not the Pi's 3V3), plus
   heatsink; budget for the OCXO too. V_BCKP from an always-on rail (or the LDO) for hot starts.
7. Leap-second *announcements* are not exposed; take them from the host (Pi) or treat the
   current offset only.

## Sources

- [HD] Quectel LC99T(IA) Hardware Design V1.0 (2024-01-25): https://quectel.com/content/uploads/2024/04/Quectel_LC99TIA_Hardware_Design_V1.0.pdf (local text: scratchpad/lc99t/spec.txt)
- [PS] Quectel LC29T(AA)&LC99T(IA) GNSS Protocol Specification V1.0 (2023-02-09): https://quectel.com/content/uploads/2024/04/Quectel_LC29TAALC99TIA_GNSS_Protocol_Specification_V1.0.pdf
- [DS11] LC99T(IA) GNSS Specification V1.1: https://mm.digikey.com/Volume0/opasdata/d220001/medias/docus/7133/Quectel_LC99T(IA)_GNSS_Specification_V1.1.pdf
- [DS10] LC99T(IA) specification V1.0: https://cdn.soselectronic.com/productdata/03/12/76e10f35/lc99tiamd.pdf
- [OV] Quectel GNSS Module Product Overview V4.4: https://forums.quectel.com/uploads/short-url/uiWVolOA3FazSxSUqO8HYYzDY90.pdf
- [PP] LC99T product page (document list, gated): https://www.quectel.com/product/gnss-lc99t/
- [FWDL] Firmware Upgrade Guide V1.6 page (Registered Users): https://www.quectel.com/download/quectel_lg69taaadafaiajarlc29taalc99tia_firmware_upgrade_guide_v1-6/
- [EVB29] LC29T(AA) EVB User Guide V1.0: https://cdn.soselectronic.com/productdata/c4/da/7fba3916/lc29taaek.pdf
- [LG69EVB] LG69T(AA,AD) EVB User Guide V1.0.0: https://forums.quectel.com/uploads/short-url/wUi6oZZSsSgNBoejOEs0sVveY5U.pdf
- [MLIB] LG69T(AA) EVB guide p.17: https://www.manualslib.com/manual/2452685/Quectel-Gnss-Series.html?page=17
- [UM2399] ST Teseo III binary image user manual Rev 5: https://www.st.com/resource/en/user_manual/um2399-st-teseo-iii-binary-image--user-manual-stmicroelectronics.pdf
- [UM3407] ST Teseo VI specifications and commands: https://st.com/resource/en/user_manual/um3407-teseo-vi-and-teseo-app2nmea-specifications-and-commands-stmicroelectronics.pdf
- [ST8100] ST STA8100GA datasheet DS13006 Rev 5: https://www.st.com/resource/en/datasheet/sta8100ga.pdf
- [STC] ST Community, "Which PPS $PSTMPPSDATA and $PSTMUTC messages related with?": https://community.st.com/t5/gnss-positioning/which-pps-pstmppsdata-and-pstmutc-messages-related-with-with/td-p/380202
- [STC4F] ST Community, Teseo-LIV4F PPS output frequency: https://community.st.com/t5/gnss-positioning/teseo-liv4f-pps-output-frequency/td-p/761754 (via search snippet only)
- [QF48719] Quectel forum, L26T quality of the PPS: https://forums.quectel.com/t/l26t-quality-of-the-pps/48719
- [QF55938] Quectel forum, non-sequential ref_sec: https://forums.quectel.com/t/55938
- [QF33260] Quectel forum, NMEA output on LC29T-AA EVB: https://forums.quectel.com/t/33260
- [ACE] Aceinna, STA8100 firmware (Teseo-Suite T5 X-Loader): https://github.com/Aceinna/docs_openrtk/blob/master/STA8100_firmware.rst
