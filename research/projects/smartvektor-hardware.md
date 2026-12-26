# ZO hardware investigation and the software reference

2026-12-10. Research, not an exact recovered product schematic. The
[patent notes](digizoid-smartvektor.md) and [component study](smartvektor-components.md)
remain context; this document adds primary-manual distinctions, actual plot
inspection and an executable ideal-circuit reference. The
[hardware review](../../plan/reviews/2026-12-10-zo-hardware.md) records plan issues
before their correction.

## What is established, and for which product

| Product/source | Established observation | Limit of the evidence |
| --- | --- | --- |
| Original ZO: [2010 manufacturer release](https://www.prnewswire.com/news-releases/digizoid-introduces-the-zotm-personal-subwoofer-for-portable-audio-92304124.html), [recovered primary documents](smartvektor/archive-sources.md) | Analog filtering declared; 32 uneven contours, multifunction control, hardware bypass; aggregate noise/THD specifications | No recovered BOM, calibrated original-unit complex response/noise spectrum or verified chip identifications |
| ZO 2.3: [manufacturer Smart Start Guide Rev. C, mirrored](https://manualzz.com/doc/32904475/zo2-smart-start-guide) | One contour selector plus low/high gain; low mode adds volume attenuation; low battery changes gain mode | This is not a separate bass/treble control model; no circuit schematic |
| ZO FS: [manufacturer 2014 Quick Start Guide, mirrored](https://www.manualzz.com/doc/66681733/digizoid-zofs-quick-start-manual) | Separate bass and treble settings, SVT setting and volume; volume spans attenuation/gain without the ZO2 gain-mode scheme | This later product must not silently become the original/2.3 reference |
| ZO2 family: [Audioholics review quoting manufacturer](https://www.audioholics.com/amplifier-reviews/digizoid-zo2) | Analog audio path, digitally selected resistance/control; no ADC/DAC audio conversion described | A digital potentiometer or MCU does not establish DSP; part numbers remain unknown |
| ZO2 changes: [contemporary comparison](https://newatlas.com/digizoid-zo2-personal-subwoofer-review/22320/) | Revised amplifier/input circuitry and contours; reported TI 16-bit control MCU | Manufacturer-derived specs and listening report, not traced board-level reverse engineering |

The software's two-tone default remains the owner's requirement. Describe it as
the intended software extension of the family/patent, and keep a bass-only ZO/ZO2
reference configuration for identification. Do not claim the original or 2.3 had
two independent tone controls, or silently substitute the ZO FS sound target.

The original production circuit, the ZO2 revisions and the ZO FS cannot be treated as one
interchangeable device. Record a target/profile ID with each reference curve, measurement
and preset mapping. For the ZO2 2.3 there is strong evidence that its bass path is the
patent's circuit ("The patent's circuit gives all six curves", below); for the others
there is none.

**The reference is the unit of the 2012 review, a ZO2 2.3**, which the owner calls "the one
i adore" (2026-12-25), and: "the ZO2 is what was reviewed there. there is a ZO3, however,
that was the sterile version". That replaces the earlier reading, here and in the ad-hoc
plan, that the 2.3 was the cleaner unit.

## Measurement evidence inspected

The [2012 ZO 2.3 review](https://int64.org/2012/01/27/the-digizoid-zo/) provides
four response plots. Viewed the original PNGs, not only their captions:
[low contours](https://int64.org/2012/01/27/the-digizoid-zo/fr_low.png),
[high contours](https://int64.org/2012/01/27/the-digizoid-zo/fr_high.png),
[gain comparison](https://int64.org/2012/01/27/the-digizoid-zo/fr_lowhigh.png), and
[other-amplifier comparison](https://int64.org/2012/01/27/the-digizoid-zo/penguin_compare.png).

The bass peak moves downward as strength increases; the response falls again
below that peak. High contours also show a lower mid/treble plateau relative to
the source trace. Therefore a fixed low shelf or gain-only interpolation is not
established as equivalent. The high/low-gain traces overlap as displayed; their
level-alignment procedure is unknown. The author specifies Xonar D2 line-out to
line-in, a 75 ohm load,
24-bit/48 kHz RMAA testing. Normalization and calibrated input voltages are not
given, so the traces cannot identify absolute gain or the clipping boundary.

The same review reports residual hiss with sensitive IEMs and control clicks.
It also reports other headphone pairings without audible hiss. These observations
support load/sensitivity/setup dependence, not a universally noiseless ZO2 or a
confirmed explanation of the preferred original texture. The review and its
measurements are the owner's own (the owner, 2026-12-25: "int64.org is my website btw,
i wrote that review").

Read off `fr_low.png` and `fr_high.png` (2026-12-25; a pixel is 0.03 and 0.07 dB, and 1.4
% of the frequency), each curve against its own level at 1 kHz:

| Contour step | Peak | At 60 Hz | At 100 Hz | At 200 Hz | At 4 kHz |
|---|---|---|---|---|---|
| 1 of 32 | 0.3 dB at 100 Hz | 0.2 | 0.3 | 0.2 | 0.0 |
| 2 | 2.3 dB at 66 Hz | 2.3 | 2.2 | 1.6 | -0.2 |
| 4 | 5.2 dB at 51 Hz | 5.2 | 4.6 | 3.0 | -0.3 |
| 8 | 8.5 dB at 35 Hz | 8.2 | 6.9 | 4.0 | -0.3 |
| 16 | 11.9 dB at 28 Hz | 10.7 | 8.4 | 4.5 | -0.4 |
| 32 | 14.8 dB at 22 Hz | 12.2 | 9.1 | 4.7 | -0.3 |

All 426 points are `libraries/media/contour/tests/zo2_measured.inc`, written by
[zo_trace.py](smartvektor/zo_trace.py), the sound card's own curve taken off.

### The patent's circuit gives all six curves

[zo_fit.py](smartvektor/zo_fit.py) fits the bass path of the application's Figure 3 to
those points, with one set of parts for all of them and only the bass resistance moving.
The best parts are within 0.11 dB of every point from 15 Hz to 20 kHz (0.025 dB rms).
Standard values near them are within 0.16 dB, and the bilinear transform at 44.1 to 192
kHz is as near. A second fit, by another reader from another tracing, gave 0.03 dB rms and
0.18 dB at worst.

The bass resistance comes out linear in the step number, `R10 + step * R`, although the
first fits left each step's resistance free. That is what a digital potentiometer of 32
equal steps does, which the application describes (paragraph 0035). It is a strong sign
that this is the circuit of the 2.3 in the bass. It also says why the peak slides: the
potentiometer lowers the corner of the input's high-pass, so the fixed bass boost behind
it is followed further down before it is cut.

What the fit does not say:

- **The parts.** The curves fix products and ratios (R3 with C3 at about 310 Hz), so many
  sets fit equally well. That the potentiometer has 10 kOhm is a choice.
- **The output capacitor.** The curves fit with and without one. Its corner depends on the
  load, 75 ohm here; with other headphones the unit may lose deep bass that this does not
  show.
- **The phase.** It was not measured. The circuit has minimum phase apart from its
  inversion, and that the unit has too is an assumption.
- **Anything that depends on the level:** clipping, noise, a detector. RMAA measures at
  one.
- **Below 15 Hz and between the six steps.** There the circuit is all there is.

Review correction: the first version of this investigation missed the RMAA
termination/setup statement. Independent review caught it and the source text
was re-read; the 75 ohm setup above replaces that erroneous "load not given" claim.

Points read off a plot are no raw complex-response data and no phase measurement. The
owner still has the unit; a loopback recording of it replaces the points, and the fit runs
again.

## Hardware numbers cannot yet calibrate coloration

Recovered [original specifications, brief and product page](smartvektor/archive-sources.md)
add primary evidence but do not remove the calibration problem. The Dec. 2009
specification lists -87.9 dB(A) noise, 87.6 dB(A) dynamic range, 0.003% THD and
-80.9 dB(A) THD+N. Reference amplitude, full bandwidth/test conditions, contour
and load are unspecified. These numbers neither identify the desired texture nor
specify a -87.9 dBFS software noise source; do not derive separate residuals from
unlike-conditioned aggregate figures.

The specification and 2010 brief say maximum input **2.0 V**, with no amplitude
convention. The original product page says **1.4 Vpp (0.5 Vrms)**. This is an
unresolved declaration difference, not evidence that a particular clipping knee
or production revision has been identified. Input/output impedance claims are
15 kohm/0.2 ohm for the original, versus 3.8 kohm low / 2.8 kohm high input and
1 ohm output for ZO2. Keep these model-specific, condition-limited declarations.
The original 840 mW/25 ohm and 190 mA/3.7 V claims lack sufficient power/current
conventions and supply-converter information to infer clipping rails. The
specification's 20 Hz–20 kHz flatness range also differs from the brief's
10 Hz–22 kHz range; neither identifies the actual low-frequency poles.

The contemporary comparison reports maximum input of 1.47 Vpp in high gain and
2.8 Vpp in low gain. For a sine these convert to about 0.520 and 0.990 Vrms. The
independent 2.3 review reports 0.250 and 1.0 Vrms, respectively. The high-gain
limits differ by about 6.36 dB. Possible reasons include revision, contour,
frequency and distortion criterion; none is established. Do not average them or
select the number that makes a preferred saturation model convenient.

Likewise a quoted THD value at 1 kHz does not characterize a 30 Hz boosted signal,
and reported output-power/impedance numbers are not measurements of the original
unit. Headphone output current, supply/battery voltage, source impedance and
frequency-dependent load can all affect a real amplifier but are absent from the
ideal patent voltage model. A software processor cannot reproduce a physical
load interaction without either identifying that interaction or declaring a
reference termination and a deliberately idealized target.

For every future nonlinear reference dataset record:

- Model/revision, serial/board evidence if available, contour and gain/volume settings.
- Input volts per digital amplitude unit, waveform RMS/peak/crest convention,
  generator/source impedance, output load and measurement tap.
- Supply/battery condition, charging state, instrument levels and bandwidth/weighting.
- DAC/ADC loopback calibration and latency/polarity alignment, capture clipping checks.
- Small-signal response and a level sweep through the operating range, including
  bass, midband, high band and multitones. Do not peak-normalize each nonlinear
  capture before identification; keep calibrated gain and distortion evidence.

The sample representation float32 is not an amplitude calibration. A configuration
such as `input_volts_per_unit_peak` must explicitly establish any volts-dependent
coloration threshold. It cannot be inferred from a nominal [-1,1] convention.

## What the recovered controls and artifact guidance imply

The [original user guide](smartvektor/archive-sources.md) explicitly states that
contour increments are greater near green than near red. Its "continuous" control
mode scans the same discrete 32 settings at four per second. Software strength
must instead define an actual continuous response path; scaling a wiper index or
linear dB value does not recover that path. Keep an optional measured 32-position
reference map for comparison without quantizing the software control to it.

The brief's page-3 illustration shows bass and treble families but gives no numeric
gain ticks, intermediate frequency ticks or measurement setup. It describes
SmartVector technology broadly, not proof that the original ZO had an implemented
two-control treble response. Its analog-filter declaration does not imply an
envelope detector or expander, despite marketing/reviewer dynamic-range language.

The ZO2 tips describe up to 20 dB near 30 Hz depending on source drive/load, warn
about distortion at strong contours/high volume, and describe green as suppressing
bass entry. This cannot replace the normalized 2.3 response plots or establish
level-adaptive gain. Hardware minimum contour and software unity bypass remain
distinct. The ZO2 troubleshooting page identifies charging noise affected by USB
source. An archived original-ZO review separately reports source/sensitive-IEM
hiss, RF interference and switching pops. These are unwanted-artifact candidates,
not evidence that adding broadband hiss creates the preferred visceral texture.

## Deriving Figure 3 instead of guessing its EQ

Source: [US20090290728A1 Figure 3 and paragraphs 0038-0045](https://patents.google.com/patent/US20090290728A1/en).
Assume ideal op-amps with AC-grounded bias, linear resistors/capacitors, rheostat
resistances P1/P2 for A1/A2, and resistive external load R2. No numeric component
values are claimed. The source has no resistance beyond R7 in this reference.

Source inconsistency: paragraph 0038 puts the A1 tap at the output side of C1, whereas
Figures 3 and 6 draw it between C5 and C1. The text is probably a slip for C5, whose far
side the same paragraph calls the output of section A. This reference follows Figure 3. A
second one: paragraph 0036 lets the peak go lower with each step for bass and treble, but
paragraph 0044, claim 31 and Figure 5 let the treble's go higher, which is right.

Let `s = j * 2*pi*f` and `parallel(a,b) = 1/(1/a + 1/b)`:

```text
Rb     = P1 + R10
Rt     = P2 + R11
Zin    = R1 + 1/(s*C1)
Zsrc   = R7 + 1/(s*C5)
Za     = parallel(Rb, Zin)
F      = (Rt + 1/(s*C4)) / (R6 + Rt + 1/(s*C4))
Zfb    = 1/(s*C3) + parallel(R3, 1/(s*C6))

Va/Vin = Za / (Zsrc + Za)
Vo/Va  = -(1/Zin) / (1/R4 + F/Zfb)
Vl/Vo  = R2 / (R2 + 1/(s*C2))
H(s)   = (Va/Vin) * (Vo/Va) * (Vl/Vo)
```

`Va` is after C5, `Vo` is the X2 output and `Vl` is the external-load voltage.
The full expression includes the loading of the input divider by C1/R1 and the
secondary feedback path. It is not the product of independently unloaded patent
blocks. C1/R1 alone is a high-pass network under this ideal assumption; calling it
a band-pass does not establish a separate upper cutoff.

In Figure 3, X1's output is wired back to its inverting input, so it is an ideal
voltage follower for the filtered non-inverting voltage. R5 connects the two ideal
amplifier outputs through resistance; it changes supplied current, not this ideal
voltage transfer. Real output impedance/current limits could make R5 matter.
The text's differential/servo/inductor terminology does not replace analyzing
these connections. This deduction does not identify the production amplifier IC.

For finite positive values of the depicted components and finite Rb/Rt/R2, the
reference has third-order rejection at DC (C5, C1 and C2) and first-order eventual
high-frequency roll-off (the C3/C6 path). It therefore cannot be replaced by an
unbounded bass shelf all the way to DC. Ideal fixed-setting behavior is linear:
it changes amplitude and phase but does not itself generate harmonics, hiss or
an envelope-dependent gain trajectory. Those require additional identified facts.

The research-only [reference program](smartvektor/ideal_circuit.py) independently
assembles eight node equations and compares their solution with this impedance
expression for 200 hypothetical parts sets at seven frequencies. On 2026-12-10:

```text
python3 research/projects/smartvektor/ideal_circuit.py
1400 node-response points; 2800 expression comparisons; worst relative discrepancy 2.65e-13
Hypothetical loading counterexample: 3.536 dB discrepancy
4 tests pass (including DC/high-frequency and fixed-setting Routh checks)
```

This validates the algebra/numeric agreement with the node formulation, not the parts
values, finite-op-amp behavior, product response, stability under moving controls,
or a digitally discretized implementation. It is not a released library; generic
math used by shipped DSP must still be an independently shippable primitive.

### Factored order and fixed-setting stability

Canceling the shared input factor gives a more useful structural reference. Let
`a=R3*(C3+C6)`, `b=(R6+Rt)*C4`, `c=R4*C3`, `d=R3*C6`, `e=Rt*C4`, and `L=R2*C2`:

```text
Dsrc = (1+s*R7*C5)*(1+s*C1*(Rb+R1)) + s*Rb*C5*(1+s*R1*C1)
Dfb  = (1+s*a)*(1+s*b) + s*c*(1+s*d)*(1+s*e)
H(s) = -Rb*R4*C1*C5*L*s^3*(1+s*a)*(1+s*b) / (Dsrc*Dfb*(1+s*L))
```

This is generically sixth order before possible cancellations, with three zeros
at DC and two at `-1/a` and `-1/b`. A three-SOS realization is therefore a possible
fixed-setting representation of this **ideal topology**, not an assertion that
three independent EQ bands recover production hardware. Do not implement it as a
single high-order direct-form section merely because the expression is compact.

For fixed finite positive parts, Dsrc is a stable positive-coefficient quadratic.
Dfb's ascending coefficients are `1, a+b+c, a*b+c*(d+e), c*d*e`. Since `a>d` and
`b>e`, the cubic Routh inequality holds: `(a+b+c)*(a*b+c*(d+e)) > c*d*e`.
Together with `-1/L`, all ideal fixed-setting poles are in the left half-plane.
This proves neither finite-op-amp nor time-varying/digital stability. Moving
controls still require an admitted update domain and transient/state tests.

The program now compares both expressions with 1400 independent node-response
points (2800 comparisons, worst relative discrepancy 2.65e-13), checks the Routh
condition over 1000 hypothetical positive parts sets, and passes four tests.
A reviewer independently derived the cancellation and checked 1400 additional
factored/impedance comparisons (worst relative discrepancy 1.05e-15).

## Digitization hazards established by research

The [digitization audit](../../plan/reviews/2026-12-11-zo-digitization.md) records
ZD-01/ZD-02, with two retained stdlib-only analysis programs:
[digital probe](smartvektor/digital_probe.py) and
[independent audit](smartvektor/digital_audit.py). Six probe tests and five audit
tests pass; these are separate from the four analog-reference tests above.

For the single hypothetical parts set, exact bilinear transformation yields
stable denominators at all six tested rates (10k, 11,111, 44.1k, 48k, 96k, 192k).
Expanding to one sixth-order polynomial and rounding coefficients to binary32
destabilizes the last four. An independent inverse-bilinear/exact-Routh analysis
confirms the Schur result. At 192 kHz an uncanceled real pole is near
1.0168317459947971; exact rational signs and GCD establish this without relying
on ill-conditioned numerical roots. Direct nearest-even rounding checks rule out
a double-rounding artifact in all 84 tested coefficients.

This is a representation hazard, not an unstable analog circuit, evidence of
desired coloration, or proof that float32 samples are unsuitable. Widening only
the accumulator cannot repair already rounded unstable coefficients. Binary64
coefficients pass this fixed-case stability check but do not establish general
numeric/transient/modulation safety. Compare sectioned/state-space designs with
explicit stored-coefficient, state and accumulator precision policies before
choosing the execution form. Per-section scaling and intermediate magnitudes also
matter; do not add a limiter to mask a numerically unstable filter.

The probe separately checks transform algebra: 30 response points match the
independent node model at **warped** analog frequencies within 1.2e-13 relative
discrepancy. At the same physical 4 kHz and Fs=10 kHz, this hypothetical circuit
instead differs by +1.873830 dB and +6.819874 degrees. Even an in-band setting
therefore needs an explicit same-Hz error budget. Prewarping, fitting or optional
oversampling need measured comparisons and declared costs; exact bilinear algebra
alone does not meet F2. Subsequent [software-only experiments](smartvektor/software-verification.md)
validate private time-domain/SOS models against an 80-digit oracle and exercise
native caller-storage/window/failure behavior. They do not validate a deployed
DSP library or an owner sound comparison.

## What has not been recovered

Searches of public patent/product/manual/review material have not recovered a
verified original-ZO BOM, op-amp/digital-potentiometer model numbers, production
schematic, original-unit complex response or calibrated nonlinear residual.
On 2026-12-11, additional board-image searches and exact text searches combining
`digizoid` with `PCB`, `disassembled`, `OPA` and `schematic` likewise produced no
verifiable component identification or traced production board. Repeated vendor
PCB specifications and unrelated electronics are not teardown evidence. This is
a bounded search result, not proof that no such documentation exists anywhere.
The live manufacturer site and an archive CDX query were inaccessible, but the
archive availability API and raw replay subsequently recovered the primary
documents listed in the [source ledger](smartvektor/archive-sources.md). Thus
original aggregate specifications are available; calibrated response/residual
captures and circuit identification remain missing. Marketing references to advanced
materials do not identify a capacitor dielectric, nonlinear element or its role.
An image associated with the newatlas MCU caption was downloaded and visually
checked; it depicts the enclosure, not a legible board. It cannot identify chips
or traces. Do not turn that caption into a claimed PCB teardown.

The provisional/PCT relationship and hypothetical circuit are not substitutes for
these missing facts. Actual component identification needs legible board evidence,
manufacturer documentation or a traceable circuit inspection. No purchase,
destructive teardown or contact with third parties has been performed.

## Identification experiments that affect the software design

1. Fit and compare small-signal **complex** response, preserving gain/polarity and
   delay calibration. Magnitude alone cannot identify an added allpass response.
2. Start with the loaded linear circuit/low-order measured model, not a compressor
   or saturation assumption. Compare a matching linear contour against the reference.
3. Sweep input level with fixed gain/contour/load. If normalized complex response
   changes or residual harmonics/IMD appear, characterize their thresholds and
   recovery before selecting a nonlinear mechanism.
4. Repeat with a high-impedance termination and representative resistive/complex
   loads. Separate the enhancement contour from amplifier/transducer interaction.
5. Check silence, burst tails, power/bypass/control transitions and interchannel
   behavior. Separate random source/charging hiss from signal-correlated character.
6. Compare at matched loudness with fixed documented settings and the owner's
   source/headphones/music. Confirm the preferred character survives after removing
   identified unwanted artifacts. Level, headphone response and settings are
   confounders, not proof of a particular mechanism.

Software work can proceed with explicit reference uncertainty; exact-hardware
fidelity cannot be declared from generic EQ tests or patent prose. The deliverables
must retain separate gates for the framework, loaded circuit mathematics,
digital-response fidelity, calibrated level/load behavior and owner-selected sound.
